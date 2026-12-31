package main

import (
	"context"
	"database/sql"
	"encoding/json"
	"errors"
	"fmt"
	"time"

	_ "modernc.org/sqlite"
)

const schema = `
PRAGMA foreign_keys = ON;
PRAGMA busy_timeout = 5000;
CREATE TABLE IF NOT EXISTS imports (
    id INTEGER PRIMARY KEY, detected INTEGER NOT NULL, accepted INTEGER NOT NULL,
    rejected INTEGER NOT NULL, issues BLOB NOT NULL
);
CREATE TABLE IF NOT EXISTS games (
    import_id INTEGER NOT NULL REFERENCES imports(id), game_index INTEGER NOT NULL,
    payload BLOB NOT NULL, PRIMARY KEY(import_id, game_index)
);
CREATE TABLE IF NOT EXISTS jobs (
    id INTEGER PRIMARY KEY, import_id INTEGER NOT NULL REFERENCES imports(id),
    owner TEXT NOT NULL, profile TEXT NOT NULL, settings BLOB NOT NULL,
    nodes_left INTEGER NOT NULL, deadline INTEGER NOT NULL,
    cancelled INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS tasks (
    job_id INTEGER NOT NULL REFERENCES jobs(id), game_index INTEGER NOT NULL,
    state TEXT NOT NULL DEFAULT 'pending', attempts INTEGER NOT NULL DEFAULT 0,
    payload BLOB, failure TEXT, PRIMARY KEY(job_id, game_index)
);
CREATE INDEX IF NOT EXISTS task_state ON tasks(state, job_id, game_index);
CREATE TABLE IF NOT EXISTS position_cache (key TEXT PRIMARY KEY, payload BLOB NOT NULL);
`

func openStore(path string) (*sql.DB, error) {
	db, err := sql.Open("sqlite", path)
	if err != nil {
		return nil, err
	}
	// One connection serialises short writes. Engine work
	// runs outside database transactions.
	db.SetMaxOpenConns(1)
	if _, err = db.Exec(schema); err == nil {
		_, err = db.Exec("UPDATE tasks SET state='pending' WHERE state='running'")
	}
	if err != nil {
		db.Close()
		return nil, err
	}
	return db, nil
}

func saveImport(ctx context.Context, db *sql.DB, batch imported) (int64, error) {
	tx, err := db.BeginTx(ctx, nil)
	if err != nil {
		return 0, err
	}
	defer tx.Rollback()
	issues, err := json.Marshal(batch.Errors)
	if err != nil {
		return 0, err
	}
	row, err := tx.ExecContext(ctx, "INSERT INTO imports(detected,accepted,rejected,issues) VALUES(?,?,?,?)",
		batch.Detected, batch.Accepted, batch.Rejected, issues)
	if err != nil {
		return 0, err
	}
	id, err := row.LastInsertId()
	if err != nil {
		return 0, err
	}
	for _, raw := range batch.Games {
		var game importedGame
		if err := json.Unmarshal(raw, &game); err != nil {
			return 0, err
		}
		if _, err := tx.ExecContext(ctx, "INSERT INTO games VALUES(?,?,?)", id, game.Index, []byte(raw)); err != nil {
			return 0, err
		}
	}
	return id, tx.Commit()
}

type reviewSettings struct {
	Profile    reviewProfile `json:"profile"`
	Thresholds thresholds    `json:"thresholds"`
}

type submitRequest struct {
	Import  int64  `json:"import_id"`
	Games   []int  `json:"game_indexes"`
	Profile string `json:"profile"`
}

func submitJob(ctx context.Context, db *sql.DB, owner string, request submitRequest,
	settings reviewSettings, config configuration) (int64, error) {
	tx, err := db.BeginTx(ctx, nil)
	if err != nil {
		return 0, err
	}
	defer tx.Rollback()
	var accepted int
	if err := tx.QueryRowContext(ctx, "SELECT accepted FROM imports WHERE id=?", request.Import).Scan(&accepted); err != nil {
		return 0, err
	}
	if accepted == 0 {
		return 0, inputError{"Import has no accepted games"}
	}
	raw, err := json.Marshal(settings)
	if err != nil {
		return 0, err
	}
	row, err := tx.ExecContext(ctx, "INSERT INTO jobs(import_id,owner,profile,settings,nodes_left,deadline) VALUES(?,?,?,?,?,?)",
		request.Import, owner, request.Profile, raw, config.JobNodes,
		time.Now().Add(time.Duration(config.JobSeconds)*time.Second).UnixMilli())
	if err != nil {
		return 0, err
	}
	id, err := row.LastInsertId()
	if err != nil {
		return 0, err
	}

	if len(request.Games) == 0 {
		_, err = tx.ExecContext(ctx, "INSERT INTO tasks(job_id,game_index) SELECT ?,game_index FROM games WHERE import_id=?", id, request.Import)
	} else {
		seen := make(map[int]bool)
		for _, index := range request.Games {
			if seen[index] {
				return 0, inputError{"Duplicate game index"}
			}
			seen[index] = true
			result, err := tx.ExecContext(ctx, "INSERT INTO tasks(job_id,game_index) SELECT ?,game_index FROM games WHERE import_id=? AND game_index=?", id, request.Import, index)
			if err != nil {
				return 0, err
			}
			count, err := result.RowsAffected()
			if err != nil {
				return 0, err
			}
			if count != 1 {
				return 0, inputError{fmt.Sprintf("Game %d was not accepted", index)}
			}
		}
	}
	if err != nil {
		return 0, err
	}
	return id, tx.Commit()
}

type task struct {
	Job      int64
	Game     int
	Owner    string
	Attempt  int
	Deadline int64
	Settings []byte
	PGN      []byte
}

func claimTask(ctx context.Context, db *sql.DB, lastOwner string) (task, error) {
	tx, err := db.BeginTx(ctx, nil)
	if err != nil {
		return task{}, err
	}
	defer tx.Rollback()
	var next task
	// Rotate across owners, then claim the oldest pending
	// game for that owner in the same transaction.
	err = tx.QueryRowContext(ctx, `SELECT t.job_id,t.game_index,j.owner,t.attempts,j.deadline,j.settings,g.payload
		FROM tasks t JOIN jobs j ON j.id=t.job_id
		JOIN games g ON g.import_id=j.import_id AND g.game_index=t.game_index
		WHERE t.state='pending' AND j.cancelled=0
		ORDER BY CASE WHEN j.owner > ? THEN 0 ELSE 1 END,j.owner,j.id,t.game_index LIMIT 1`, lastOwner).
		Scan(&next.Job, &next.Game, &next.Owner, &next.Attempt, &next.Deadline, &next.Settings, &next.PGN)
	if err != nil {
		return task{}, err
	}
	if _, err := tx.ExecContext(ctx, "UPDATE tasks SET state='running',attempts=attempts+1 WHERE job_id=? AND game_index=?",
		next.Job, next.Game); err != nil {
		return task{}, err
	}
	next.Attempt++
	return next, tx.Commit()
}

type jobStatus struct {
	ID        int64             `json:"job_id"`
	Profile   string            `json:"profile"`
	Status    string            `json:"status"`
	Detected  int               `json:"detected"`
	Accepted  int               `json:"accepted"`
	Rejected  int               `json:"rejected"`
	Queued    int               `json:"queued_games"`
	Completed int               `json:"completed_games"`
	Remaining int               `json:"remaining_games"`
	Failed    int               `json:"failed_games"`
	Cancelled int               `json:"cancelled_games"`
	Pending   int               `json:"pending_games"`
	Running   int               `json:"running_games"`
	Progress  float64           `json:"progress"`
	Errors    []json.RawMessage `json:"errors"`
}

func describeJob(ctx context.Context, db *sql.DB, id int64) (jobStatus, error) {
	status := jobStatus{ID: id, Errors: []json.RawMessage{}}
	tx, err := db.BeginTx(ctx, nil)
	if err != nil {
		return status, err
	}
	defer tx.Rollback()
	var cancelled bool
	var rejected []byte
	err = tx.QueryRowContext(ctx, `SELECT j.profile,j.cancelled,i.detected,i.accepted,i.rejected,i.issues
		FROM jobs j JOIN imports i ON i.id=j.import_id WHERE j.id=?`, id).
		Scan(&status.Profile, &cancelled, &status.Detected, &status.Accepted, &status.Rejected, &rejected)
	if err != nil {
		return status, err
	}
	if err := json.Unmarshal(rejected, &status.Errors); err != nil {
		return status, err
	}
	rows, err := tx.QueryContext(ctx, "SELECT game_index,state,coalesce(failure,'') FROM tasks WHERE job_id=? ORDER BY game_index", id)
	if err != nil {
		return status, err
	}
	defer rows.Close()
	for rows.Next() {
		var index int
		var state, failure string
		if err := rows.Scan(&index, &state, &failure); err != nil {
			return status, err
		}
		status.Queued++
		switch state {
		case "pending":
			status.Pending++
		case "running":
			status.Running++
		case "complete":
			status.Completed++
		case "failed":
			status.Failed++
			payload, err := json.Marshal(importIssue{Index: index, Reason: failure})
			if err != nil {
				return status, err
			}
			status.Errors = append(status.Errors, payload)
		case "cancelled":
			status.Cancelled++
		}
	}
	if err := rows.Err(); err != nil {
		return status, err
	}
	status.Remaining = status.Pending + status.Running
	if status.Queued > 0 {
		status.Progress = float64(status.Queued-status.Remaining) / float64(status.Queued)
	}
	switch {
	case cancelled:
		status.Status = "cancelled"
	case status.Running > 0 || (status.Remaining > 0 && status.Completed+status.Failed > 0):
		status.Status = "running"
	case status.Pending > 0:
		status.Status = "queued"
	case status.Failed > 0:
		status.Status = "failed"
	default:
		status.Status = "complete"
	}
	return status, nil
}

func finishedResults(ctx context.Context, db *sql.DB, id int64) ([]json.RawMessage, error) {
	rows, err := db.QueryContext(ctx, "SELECT payload FROM tasks WHERE job_id=? AND state='complete' ORDER BY game_index", id)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	results := []json.RawMessage{}
	for rows.Next() {
		var raw []byte
		if err := rows.Scan(&raw); err != nil {
			return nil, err
		}
		results = append(results, json.RawMessage(raw))
	}
	return results, rows.Err()
}

func cancelJob(ctx context.Context, db *sql.DB, id int64) error {
	tx, err := db.BeginTx(ctx, nil)
	if err != nil {
		return err
	}
	defer tx.Rollback()
	var exists int
	if err := tx.QueryRowContext(ctx, "SELECT 1 FROM jobs WHERE id=?", id).Scan(&exists); err != nil {
		return err
	}
	result, err := tx.ExecContext(ctx, "UPDATE tasks SET state='cancelled' WHERE job_id=? AND state IN ('pending','running')", id)
	if err != nil {
		return err
	}
	count, err := result.RowsAffected()
	if err != nil {
		return err
	}
	if count > 0 {
		if _, err := tx.ExecContext(ctx, "UPDATE jobs SET cancelled=1 WHERE id=?", id); err != nil {
			return err
		}
	}
	return tx.Commit()
}

var errBudget = errors.New("Review job node budget exhausted")
