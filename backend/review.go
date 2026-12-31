package main

import (
	"context"
	"database/sql"
	"encoding/json"
	"errors"
	"fmt"
	"log"
	"strconv"
	"strings"
	"sync"
	"time"
)

type reviewProfile struct {
	Depth         int   `json:"depth"`
	Nodes         int64 `json:"nodes"`
	ProcessMillis int   `json:"process_ms"`
	MultiPV       int   `json:"multipv"`
}

type thresholds struct {
	Excellent  int `json:"excellent"`
	Good       int `json:"good"`
	Inaccuracy int `json:"inaccuracy"`
	Mistake    int `json:"mistake"`
}

type configuration struct {
	ReviewWorkers int                      `json:"review_workers"`
	LiveWorkers   int                      `json:"live_workers"`
	JobNodes      int64                    `json:"job_nodes"`
	JobSeconds    int                      `json:"job_seconds"`
	Profiles      map[string]reviewProfile `json:"profiles"`
	Thresholds    thresholds               `json:"thresholds"`
}

func defaultConfig() configuration {
	return configuration{ReviewWorkers: 2, LiveWorkers: 1, JobNodes: 20_000_000, JobSeconds: 900,
		Profiles: map[string]reviewProfile{
			"quick": {2, 2500, 5000, 1}, "standard": {4, 15000, 8000, 1}, "deeper": {6, 50000, 12000, 1},
		}, Thresholds: thresholds{15, 40, 90, 180}}
}

func (c configuration) validate() error {
	if c.ReviewWorkers < 1 || c.ReviewWorkers > 64 || c.LiveWorkers < 1 || c.LiveWorkers > 64 ||
		c.JobNodes < 1 || c.JobSeconds < 1 || c.JobSeconds > 86400 {
		return inputError{"Invalid worker or job budget settings"}
	}
	for _, name := range []string{"quick", "standard", "deeper"} {
		if _, ok := c.Profiles[name]; !ok {
			return inputError{"Missing review profile " + name}
		}
	}
	for name, profile := range c.Profiles {
		if name == "" || profile.Depth < 1 || profile.Depth > 64 || profile.Nodes < 1 ||
			profile.Nodes > c.JobNodes || profile.ProcessMillis < 1 || profile.ProcessMillis > 60000 || profile.MultiPV != 1 {
			return inputError{"Invalid review profile " + name}
		}
	}
	t := c.Thresholds
	if t.Excellent < 0 || t.Good <= t.Excellent || t.Inaccuracy <= t.Good || t.Mistake <= t.Inaccuracy {
		return inputError{"Classification thresholds must be non-negative and ascending"}
	}
	return nil
}

type reviewedPly struct {
	Ply          int      `json:"ply"`
	MoveNumber   int64    `json:"move_number"`
	Colour       string   `json:"colour"`
	Played       string   `json:"played_move"`
	SAN          string   `json:"san"`
	Best         *string  `json:"best_move"`
	Before       *score   `json:"evaluation_before"`
	After        *score   `json:"evaluation_after"`
	DeltaCP      *int     `json:"delta_cp"`
	DeltaMate    *int     `json:"delta_mate_plies"`
	Class        string   `json:"classification"`
	PV           []string `json:"principal_variation"`
	BeforeSearch analysis `json:"before_search"`
	AfterSearch  analysis `json:"after_search"`
}

type gameReview struct {
	Index     int           `json:"game_index"`
	Moves     []reviewedPly `json:"moves"`
	CacheHits int           `json:"cache_hits"`
	ElapsedMS int64         `json:"elapsed_ms"`
}

func moverScore(raw *score, after bool) *score {
	if raw == nil {
		return nil
	}
	value := *raw
	value.Perspective = "mover"
	if after {
		value.Value = -value.Value
		if value.Kind == "mate_plies" {
			// Report mate distance from the original position,
			// including the played move. Mate zero is terminal.
			if value.Value < 0 {
				value.Value--
			} else {
				value.Value++
			}
		}
	}
	return &value
}

func classify(played string, best *string, before, after *score, limits thresholds) (string, *int, *int) {
	if before == nil || after == nil {
		return "unscored", nil, nil
	}
	var cp, mate *int
	if before.Kind == "centipawns" && after.Kind == "centipawns" {
		delta := after.Value - before.Value
		cp = &delta
	} else if before.Kind == "mate_plies" && after.Kind == "mate_plies" &&
		(before.Value < 0) == (after.Value < 0) {
		delta := after.Value - before.Value
		mate = &delta
	}
	if best != nil && played == *best {
		return "best", cp, mate
	}
	if cp != nil {
		switch loss := -*cp; {
		case loss <= limits.Excellent:
			return "excellent", cp, nil
		case loss <= limits.Good:
			return "good", cp, nil
		case loss <= limits.Inaccuracy:
			return "inaccuracy", cp, nil
		case loss <= limits.Mistake:
			return "mistake", cp, nil
		default:
			return "blunder", cp, nil
		}
	}
	rank := func(value *score) int {
		if value.Kind == "centipawns" {
			return 0
		}
		if value.Value < 0 {
			return -1
		}
		return 1
	}
	switch {
	case rank(after) < rank(before):
		return "blunder", nil, mate
	case rank(after) > rank(before):
		return "excellent", nil, mate
	case mate != nil && *mate > 0:
		return "mistake", nil, mate
	default:
		return "good", nil, mate
	}
}

type scheduler struct {
	db        *sql.DB
	engine    *engineClient
	search    func(context.Context, searchRequest) (analysis, error)
	ctx       context.Context
	stop      context.CancelFunc
	workers   sync.WaitGroup
	claim     sync.Mutex
	lastOwner string
	activeMu  sync.Mutex
	active    map[[2]int64]context.CancelFunc
}

func newScheduler(db *sql.DB, engine *engineClient) *scheduler {
	ctx, stop := context.WithCancel(context.Background())
	return &scheduler{db: db, engine: engine, search: engine.run, ctx: ctx, stop: stop,
		active: make(map[[2]int64]context.CancelFunc)}
}

func (s *scheduler) start(n int) {
	for range n {
		s.workers.Add(1)
		go func() { defer s.workers.Done(); s.worker() }()
	}
}

func (s *scheduler) close() { s.stop(); s.workers.Wait() }

func (s *scheduler) interrupt(job int64) {
	s.activeMu.Lock()
	defer s.activeMu.Unlock()
	for key, cancel := range s.active {
		if key[0] == job {
			cancel()
		}
	}
}

func (s *scheduler) worker() {
	tick := time.NewTicker(25 * time.Millisecond)
	defer tick.Stop()
	for s.ctx.Err() == nil {
		s.claim.Lock()
		next, err := claimTask(s.ctx, s.db, s.lastOwner)
		if err == nil {
			s.lastOwner = next.Owner
		}
		s.claim.Unlock()
		if err != nil {
			if !errors.Is(err, sql.ErrNoRows) && s.ctx.Err() == nil {
				log.Printf("Review claim: %v", err)
			}
			select {
			case <-s.ctx.Done():
				return
			case <-tick.C:
			}
			continue
		}
		s.run(next)
	}
}

func (s *scheduler) run(work task) {
	key := [2]int64{work.Job, int64(work.Game)}
	ctx, cancel := context.WithDeadline(s.ctx, time.UnixMilli(work.Deadline))
	s.activeMu.Lock()
	s.active[key] = cancel
	s.activeMu.Unlock()
	defer func() {
		cancel()
		s.activeMu.Lock()
		delete(s.active, key)
		s.activeMu.Unlock()
	}()

	// Cancellation can be committed before this worker has
	// registered its context. Check the durable state too.
	var state string
	if err := s.db.QueryRowContext(s.ctx, "SELECT state FROM tasks WHERE job_id=? AND game_index=?", work.Job, work.Game).Scan(&state); err != nil {
		if s.ctx.Err() == nil {
			log.Printf("Read review state: %v", err)
		}
		return
	}
	if state != "running" {
		return
	}

	started := time.Now()
	result, err := s.review(ctx, work)
	result.ElapsedMS = time.Since(started).Milliseconds()
	var payload []byte
	if err == nil {
		payload, err = json.Marshal(result)
	}
	if s.ctx.Err() != nil {
		return
	} // Leave the task for restart recovery.
	state = "complete"
	failure := ""
	if err != nil {
		state = "failed"
		failure = err.Error()
		if work.Attempt < 2 && ctx.Err() == nil && !errors.Is(err, errBudget) {
			state = "pending"
		}
	}
	// The condition fences a late worker after cancellation.
	if _, err := s.db.ExecContext(s.ctx, "UPDATE tasks SET state=?,payload=?,failure=? WHERE job_id=? AND game_index=? AND state='running'",
		state, payload, failure, work.Job, work.Game); err != nil && s.ctx.Err() == nil {
		log.Printf("Save review result: %v", err)
	}
}

func (s *scheduler) review(ctx context.Context, work task) (gameReview, error) {
	var game importedGame
	var settings reviewSettings
	if err := json.Unmarshal(work.PGN, &game); err != nil {
		return gameReview{}, err
	}
	if err := json.Unmarshal(work.Settings, &settings); err != nil {
		return gameReview{}, err
	}
	result := gameReview{Index: game.Index, Moves: []reviewedPly{}}
	if len(game.Mainline) == 0 {
		return result, ctx.Err()
	}
	moves := make([]string, len(game.Mainline))
	for index, move := range game.Mainline {
		moves[index] = move.Move
	}
	before, hit, err := s.position(ctx, work.Job, game, moves[:0], settings.Profile)
	if err != nil {
		return result, err
	}
	if hit {
		result.CacheHits++
	}

	for index, item := range game.Mainline {
		after, hit, err := s.position(ctx, work.Job, game, moves[:index+1], settings.Profile)
		if err != nil {
			return result, err
		}
		if hit {
			result.CacheHits++
		}
		fen := game.Initial
		if index > 0 {
			fen = game.Mainline[index-1].FEN
		}
		fields := strings.Fields(fen)
		number, _ := strconv.ParseInt(fields[5], 10, 64)
		colour := "white"
		if fields[1] == "b" {
			colour = "black"
		}
		previous, current := moverScore(before.Score, false), moverScore(after.Score, true)
		class, cp, mate := classify(item.Move, before.Best, previous, current, settings.Thresholds)
		result.Moves = append(result.Moves, reviewedPly{index + 1, number, colour, item.Move, item.SAN, before.Best,
			previous, current, cp, mate, class, before.PV, before, after})
		// The next ply starts at the just-analysed position.
		before = after
	}
	return result, nil
}

func (s *scheduler) position(ctx context.Context, job int64, game importedGame,
	moves []string, profile reviewProfile) (analysis, bool, error) {
	key, err := cacheIdentity(game, len(moves), profile, s.engine)
	if err != nil {
		return analysis{}, false, err
	}
	var raw []byte
	err = s.db.QueryRowContext(ctx, "SELECT payload FROM position_cache WHERE key=?", key).Scan(&raw)
	if err == nil {
		var result analysis
		err = json.Unmarshal(raw, &result)
		return result, true, err
	}
	if !errors.Is(err, sql.ErrNoRows) {
		return analysis{}, false, err
	}

	// Reserve work before spawning a child. A crash can
	// spend the reservation but never resets the job cap.
	row, err := s.db.ExecContext(ctx, "UPDATE jobs SET nodes_left=nodes_left-? WHERE id=? AND nodes_left>=? AND cancelled=0",
		profile.Nodes, job, profile.Nodes)
	if err != nil {
		return analysis{}, false, err
	}
	reserved, err := row.RowsAffected()
	if err != nil {
		return analysis{}, false, err
	}
	if reserved != 1 {
		return analysis{}, false, errBudget
	}
	process, cancel := context.WithTimeout(ctx, time.Duration(profile.ProcessMillis)*time.Millisecond)
	result, err := s.search(process, searchRequest{FEN: game.Initial, Moves: moves, Depth: profile.Depth, Nodes: profile.Nodes})
	cancel()
	if err != nil {
		return analysis{}, false, fmt.Errorf("Search at position %d: %w", len(moves), err)
	}
	if _, err := s.db.ExecContext(ctx, "UPDATE jobs SET nodes_left=nodes_left+? WHERE id=?",
		profile.Nodes-result.Nodes, job); err != nil {
		return analysis{}, false, err
	}

	// Fixed-depth and fixed-node results are reusable under
	// identical limits. Skip partial or unscored responses.
	if result.Score != nil && result.Termination != "time_limit" && result.Termination != "cancelled" {
		raw, err = json.Marshal(result)
		if err != nil {
			return analysis{}, false, err
		}
		if _, err := s.db.ExecContext(ctx, "INSERT OR IGNORE INTO position_cache VALUES(?,?)", key, raw); err != nil {
			return analysis{}, false, err
		}
	}
	return result, false, nil
}
