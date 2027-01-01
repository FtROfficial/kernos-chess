package main

import (
	"bufio"
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"os/exec"
	"strconv"
	"strings"
	"time"
)

const (
	startFEN = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
	pgnLimit = 16 << 20
)

type importedMove struct {
	SAN  string `json:"san"`
	Move string `json:"move"`
	FEN  string `json:"fen"`
	Key  string `json:"position_key"`
}

type importedGame struct {
	Index    int            `json:"game_index"`
	Initial  string         `json:"initial_fen"`
	Key      string         `json:"initial_key"`
	Mainline []importedMove `json:"mainline"`
}

type importIssue struct {
	Index  int    `json:"game_index"`
	Line   int    `json:"line,omitempty"`
	Column int    `json:"column,omitempty"`
	Reason string `json:"reason"`
}

type imported struct {
	Detected int               `json:"detected"`
	Accepted int               `json:"accepted"`
	Rejected int               `json:"rejected"`
	Games    []json.RawMessage `json:"games"`
	Errors   []importIssue     `json:"errors"`
}

type score struct {
	Kind        string `json:"kind"`
	Value       int    `json:"value"`
	Perspective string `json:"perspective"`
}

type analysis struct {
	Schema      int      `json:"schema_version"`
	Engine      string   `json:"engine_version"`
	Evaluator   string   `json:"evaluator_version"`
	Model       *string  `json:"model_version"`
	Best        *string  `json:"best_move"`
	PV          []string `json:"principal_variation"`
	Score       *score   `json:"score"`
	Depth       int      `json:"depth"`
	Nodes       int64    `json:"nodes"`
	NPS         int64    `json:"nps"`
	Elapsed     int64    `json:"elapsed_ms"`
	Termination string   `json:"termination_reason"`
}

type searchRequest struct {
	FEN      string   `json:"fen"`
	Moves    []string `json:"moves"`
	Depth    int      `json:"depth"`
	Nodes    int64    `json:"nodes"`
	MoveTime int      `json:"movetime_ms"`
}

type engineClient struct {
	modelPath string
	valueOnly bool
	path      string
	identity  string
	version   analysis
}

type inputError struct{ message string }

func (e inputError) Error() string { return e.message }

func newEngine(path, modelPath string, valueOnly bool) (*engineClient, error) {
	if valueOnly && modelPath == "" {
		return nil, errors.New("Value-only mode requires a model")
	}
	file, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer file.Close()
	hash := sha256.New()
	if _, err = io.Copy(hash, file); err != nil {
		return nil, err
	}
	if modelPath != "" {
		model, err := os.Open(modelPath)
		if err != nil {
			return nil, err
		}
		defer model.Close()
		// The cache binds to file contents as well as to model
		// identity and evaluator mode returned by the child.
		modelHash := sha256.New()
		if _, err = io.Copy(modelHash, model); err != nil {
			return nil, err
		}
		hash.Write(modelHash.Sum(nil))
	}
	engine := &engineClient{path: path, modelPath: modelPath, valueOnly: valueOnly, identity: hex.EncodeToString(hash.Sum(nil))}
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	engine.version, err = engine.run(ctx, searchRequest{FEN: startFEN, Depth: 1, Nodes: 1})
	if err != nil {
		return nil, fmt.Errorf("engine readiness: %w", err)
	}
	return engine, nil
}

func (e *engineClient) run(ctx context.Context, search searchRequest) (analysis, error) {
	args := []string{"analyse", "--fen", search.FEN, "--depth", strconv.Itoa(search.Depth),
		"--nodes", strconv.FormatInt(search.Nodes, 10)}
	if search.MoveTime > 0 {
		args = append(args, "--movetime", strconv.Itoa(search.MoveTime))
	}
	if e.modelPath != "" {
		args = append(args, "--model", e.modelPath)
		if e.valueOnly {
			args = append(args, "--value-only")
		}
	}
	if len(search.Moves) != 0 {
		args = append(append(args, "--moves"), search.Moves...)
	}
	cmd := exec.CommandContext(ctx, e.path, args...)
	var stderr bytes.Buffer
	cmd.Stderr = &stderr
	output, err := cmd.Output()
	if err != nil {
		var report struct {
			Error struct{ Code, Message string }
		}
		if ctx.Err() != nil {
			return analysis{}, ctx.Err()
		}
		if json.Unmarshal(stderr.Bytes(), &report) == nil &&
			(report.Error.Code == "invalid_fen" || report.Error.Code == "invalid_move") {
			return analysis{}, inputError{report.Error.Message}
		}
		return analysis{}, fmt.Errorf("engine process failed: %w", err)
	}
	var result analysis
	if err := json.Unmarshal(output, &result); err != nil {
		return analysis{}, fmt.Errorf("invalid engine response: %w", err)
	}
	if result.Schema != 1 || result.Engine == "" || result.Evaluator == "" ||
		result.Nodes < 0 || result.Nodes > search.Nodes {
		return analysis{}, errors.New("invalid engine response metadata")
	}
	if e.version.Engine != "" && (result.Engine != e.version.Engine ||
		result.Evaluator != e.version.Evaluator || !sameModel(result.Model, e.version.Model)) {
		return analysis{}, errors.New("engine version changed; restart the service")
	}
	return result, nil
}

func sameModel(left, right *string) bool {
	return left == nil && right == nil || left != nil && right != nil && *left == *right
}

func (e *engineClient) importPGN(ctx context.Context, body []byte) (imported, error) {
	cmd := exec.CommandContext(ctx, e.path, "import-pgn")
	cmd.Stdin = bytes.NewReader(body)
	stdout, err := cmd.StdoutPipe()
	if err != nil {
		return imported{}, err
	}
	if err := cmd.Start(); err != nil {
		return imported{}, err
	}
	waited := false
	defer func() {
		// A malformed process record can stop the reader
		// before EOF. Always reap that child as well.
		if !waited {
			_ = cmd.Process.Kill()
			_ = cmd.Wait()
		}
	}()

	batch := imported{Games: []json.RawMessage{}, Errors: []importIssue{}}
	lines := bufio.NewReader(stdout)
	summary := false
	index := 0
	for {
		line, err := lines.ReadBytes('\n')
		if err == io.EOF && len(line) == 0 {
			break
		}
		if err != nil {
			return imported{}, err
		}
		var envelope struct {
			Type   string
			Schema int `json:"schema_version"`
			Index  int `json:"game_index"`
		}
		if json.Unmarshal(line, &envelope) != nil || envelope.Schema != 1 || summary {
			return imported{}, errors.New("invalid PGN process response")
		}
		switch envelope.Type {
		case "game", "error":
			index++
			if envelope.Index != index {
				return imported{}, errors.New("invalid game index")
			}
			if envelope.Type == "game" {
				batch.Games = append(batch.Games, json.RawMessage(bytes.TrimSpace(line)))
			} else {
				var issue importIssue
				if err := json.Unmarshal(line, &issue); err != nil {
					return imported{}, err
				}
				batch.Errors = append(batch.Errors, issue)
			}
		case "summary":
			if err := json.Unmarshal(line, &batch); err != nil {
				return imported{}, err
			}
			summary = true
		default:
			return imported{}, errors.New("unexpected PGN process record")
		}
	}
	waited = true
	if err := cmd.Wait(); err != nil {
		if ctx.Err() != nil {
			return imported{}, ctx.Err()
		}
		return imported{}, fmt.Errorf("PGN process failed: %w", err)
	}
	if !summary || batch.Detected != index || batch.Accepted != len(batch.Games) ||
		batch.Rejected != len(batch.Errors) {
		return imported{}, errors.New("inconsistent PGN process totals")
	}
	return batch, nil
}

func cacheIdentity(game importedGame, ply int, profile reviewProfile, engine *engineClient) (string, error) {
	keys := []string{game.Key}
	fen := game.Initial
	for _, move := range game.Mainline[:ply] {
		keys = append(keys, move.Key)
		fen = move.FEN
	}
	fields := strings.Fields(fen)
	if len(fields) != 6 {
		return "", errors.New("invalid cached game FEN")
	}
	clock, err := strconv.ParseUint(fields[4], 10, 64)
	if err != nil {
		return "", err
	}
	// Positions before the latest pawn move or capture cannot
	// repeat. Keep the complete known reversible suffix.
	if clock < uint64(len(keys)-1) {
		keys = keys[len(keys)-1-int(clock):]
	}
	identity, err := json.Marshal(struct {
		Position                  string
		History                   []string
		Binary, Engine, Evaluator string
		Model                     *string
		Profile                   reviewProfile
	}{strings.Join(fields[:5], " "), keys, engine.identity, engine.version.Engine,
		engine.version.Evaluator, engine.version.Model, profile})
	if err != nil {
		return "", err
	}
	return fmt.Sprintf("%x", sha256.Sum256(identity)), nil
}
