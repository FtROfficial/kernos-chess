package main

import (
	"context"
	"encoding/json"
	"errors"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
	"time"
)

const mixedPGN = `[Event "One"]
1.e4 e5 *

[Event "Rejected"]
1.e5 *

[Event "Two"]
1.d4 d5 *
`

func fixtureEngine(t *testing.T) *engineClient {
	t.Helper()
	path := os.Getenv("KCI_ENGINE")
	if path == "" {
		path = "../build/kci"
	}
	engine, err := newEngine(path, "", false)
	if err != nil {
		t.Fatal(err)
	}
	return engine
}

func request(t *testing.T, handler http.Handler, method, path, body string, code int, dest any) {
	t.Helper()
	req := httptest.NewRequest(method, path, strings.NewReader(body))
	req.Header.Set("X-KCI-Client", "fixture")
	reply := httptest.NewRecorder()
	handler.ServeHTTP(reply, req)
	if reply.Code != code {
		t.Fatalf("%s %s = %d: %s", method, path, reply.Code, reply.Body.String())
	}
	if dest != nil {
		if err := json.Unmarshal(reply.Body.Bytes(), dest); err != nil {
			t.Fatal(err)
		}
	}
}

func waitJob(t *testing.T, handler http.Handler, path, status string) jobStatus {
	t.Helper()
	until := time.Now().Add(5 * time.Second)
	var progress jobStatus
	for time.Now().Before(until) {
		request(t, handler, "GET", path, "", 200, &progress)
		if progress.Status == status {
			return progress
		}
		if progress.Status == "failed" {
			t.Fatalf("Job failed: %+v", progress)
		}
		time.Sleep(10 * time.Millisecond)
	}
	t.Fatalf("Expected %s: %+v", status, progress)
	return progress
}

func TestReviewPartialResultsCancelCacheAndLive(t *testing.T) {
	path := filepath.Join(t.TempDir(), "reviews.sqlite")
	db, err := openStore(path)
	if err != nil {
		t.Fatal(err)
	}
	defer db.Close()
	engine := fixtureEngine(t)
	queue := newScheduler(db, engine)
	defer queue.close()
	secondStarted := make(chan struct{})
	var ready sync.Once
	queue.search = func(ctx context.Context, search searchRequest) (analysis, error) {
		if len(search.Moves) > 0 && search.Moves[0] == "d2d4" {
			ready.Do(func() { close(secondStarted) })
			<-ctx.Done()
			return analysis{}, ctx.Err()
		}
		return engine.run(ctx, search)
	}
	config := defaultConfig()
	app := application{db, engine, queue, config, make(chan struct{}, 1)}
	handler := app.routes()
	request(t, handler, "GET", "/api/v1/health", "", 200, nil)
	request(t, handler, "GET", "/api/v1/engine/status", "", 200, nil)
	request(t, handler, "POST", "/api/v1/pgn/import", mixedPGN, 201, nil)
	request(t, handler, "POST", "/api/v1/pgn/review", `{"import_id":1,"profile":"quick"}`, 202, nil)
	job := "/api/v1/analysis/jobs/1"
	queue.start(1)
	select {
	case <-secondStarted:
	case <-time.After(5 * time.Second):
		t.Fatal("Second game did not start")
	}
	progress := waitJob(t, handler, job, "running")
	if progress.Completed != 1 || progress.Remaining != 1 || progress.Rejected != 1 || progress.Progress != 0.5 {
		t.Fatalf("Unexpected partial progress: %+v", progress)
	}
	var partial struct{ Results []gameReview }
	request(t, handler, "GET", job+"/results", "", 200, &partial)
	if len(partial.Results) != 1 || len(partial.Results[0].Moves) != 2 || partial.Results[0].Moves[1].Colour != "black" {
		t.Fatalf("Unexpected partial results: %+v", partial)
	}
	var live analysis
	request(t, handler, "POST", "/api/v1/engine/move", `{"fen":"`+startFEN+`","depth":2}`, 200, &live)
	if live.Best == nil {
		t.Fatal("Live request failed while the review worker was occupied")
	}
	request(t, handler, "POST", "/api/v1/engine/analyse", `{"fen":"invalid"}`, 400, nil)
	request(t, handler, "POST", job+"/cancel", "", 200, &progress)
	if progress.Completed != 1 || progress.Cancelled != 1 || progress.Status != "cancelled" {
		t.Fatalf("Unexpected cancelled progress: %+v", progress)
	}
	request(t, handler, "POST", "/api/v1/pgn/review", `{"import_id":1,"profile":"quick","game_indexes":[1]}`, 202, nil)
	waitJob(t, handler, "/api/v1/analysis/jobs/2", "complete")
	request(t, handler, "GET", "/api/v1/analysis/jobs/2/results", "", 200, &partial)
	if len(partial.Results) != 1 || partial.Results[0].CacheHits != 3 {
		t.Fatalf("Repeated review did not use all position cache entries: %+v", partial)
	}

	queue.close()
	if err := db.Close(); err != nil {
		t.Fatal(err)
	}
	reopened, err := openStore(path)
	if err != nil {
		t.Fatal(err)
	}
	defer reopened.Close()
	results, err := finishedResults(context.Background(), reopened, 1)
	if err != nil || len(results) != 1 {
		t.Fatalf("Completed result lost after restart: %v %v", results, err)
	}
}

func TestRecoveryRetryAndFairClaim(t *testing.T) {
	ctx := context.Background()
	path := filepath.Join(t.TempDir(), "recovery.sqlite")
	db, err := openStore(path)
	if err != nil {
		t.Fatal(err)
	}
	engine := fixtureEngine(t)
	batch, err := engine.importPGN(ctx, []byte(mixedPGN))
	if err != nil {
		t.Fatal(err)
	}
	id, err := saveImport(ctx, db, batch)
	if err != nil {
		t.Fatal(err)
	}
	config := defaultConfig()
	settings := reviewSettings{config.Profiles["quick"], config.Thresholds}
	for _, owner := range []string{"alpha", "beta"} {
		if _, err := submitJob(ctx, db, owner, submitRequest{Import: id, Profile: "quick"}, settings, config); err != nil {
			t.Fatal(err)
		}
	}
	first, err := claimTask(ctx, db, "")
	if err != nil || first.Owner != "alpha" {
		t.Fatalf("Unexpected first claim: %+v, %v", first, err)
	}
	second, err := claimTask(ctx, db, first.Owner)
	if err != nil || second.Owner != "beta" {
		t.Fatalf("Unfair claim: %+v, %v", second, err)
	}
	if err := db.Close(); err != nil {
		t.Fatal(err)
	}

	db, err = openStore(path)
	if err != nil {
		t.Fatal(err)
	}
	defer db.Close()
	var pending int
	if err := db.QueryRow("SELECT count(*) FROM tasks WHERE state='pending'").Scan(&pending); err != nil || pending != 4 {
		t.Fatalf("Recovery did not requeue just the unfinished games: %d %v", pending, err)
	}
	queue := newScheduler(db, engine)
	defer queue.close()
	var call atomic.Int32
	queue.search = func(ctx context.Context, req searchRequest) (analysis, error) {
		// The first failed child after restart belonged to an
		// already claimed game, so fail a fresh job separately.
		if call.Add(1) == 1 {
			return analysis{}, errors.New("Simulated child exit")
		}
		return engine.run(ctx, req)
	}
	if _, err := submitJob(ctx, db, "aardvark", submitRequest{Import: id, Games: []int{1}, Profile: "quick"}, settings, config); err != nil {
		t.Fatal(err)
	}
	queue.start(1)
	handler := application{db, engine, queue, config, make(chan struct{}, 1)}.routes()
	waitJob(t, handler, "/api/v1/analysis/jobs/3", "complete")
	var attempts int
	if err := db.QueryRow("SELECT attempts FROM tasks WHERE job_id=3").Scan(&attempts); err != nil || attempts != 2 {
		t.Fatalf("Expected one recovered process retry, got %d: %v", attempts, err)
	}
	waitJob(t, handler, "/api/v1/analysis/jobs/1", "complete")
	waitJob(t, handler, "/api/v1/analysis/jobs/2", "complete")
}

func TestCacheContextAndScoring(t *testing.T) {
	engine := fixtureEngine(t)
	p := defaultConfig().Profiles["quick"]
	game := importedGame{Initial: startFEN, Key: "start", Mainline: []importedMove{
		{FEN: "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 4 3", Key: "start"},
	}}
	key := func(game importedGame, profile reviewProfile) string {
		t.Helper()
		id, err := cacheIdentity(game, 1, profile, engine)
		if err != nil {
			t.Fatal(err)
		}
		return id
	}
	original := key(game, p)
	game.Key = "different-history"
	if original == key(game, p) {
		t.Fatal("Cache leaked across histories")
	}
	game.Key = "start"
	p.Depth++
	if original == key(game, p) {
		t.Fatal("Cache leaked across profiles")
	}
	p.Depth--
	game.Mainline[0].FEN = strings.Replace(game.Mainline[0].FEN, "- 4 3", "- 5 3", 1)
	if original == key(game, p) {
		t.Fatal("Cache leaked across halfmove clocks")
	}
	game.Mainline[0].FEN = strings.Replace(game.Mainline[0].FEN, "- 5 3", "- 4 3", 1)
	engine.version.Evaluator += "-different"
	if original == key(game, p) {
		t.Fatal("Cache leaked across evaluators")
	}

	before := moverScore(&score{Kind: "centipawns", Value: 55}, false)
	after := moverScore(&score{Kind: "centipawns", Value: 60}, true)
	label, cp, _ := classify("a2a3", nil, before, after, defaultConfig().Thresholds)
	if label != "mistake" || cp == nil || *cp != -115 {
		t.Fatalf("Score change is incorrect: %s %v", label, cp)
	}
	label, cp, _ = classify("a2a3", nil, before, moverScore(&score{Kind: "mate_plies", Value: 1}, true), defaultConfig().Thresholds)
	if label != "blunder" || cp != nil {
		t.Fatal("Mate distance was treated as centipawns")
	}
	if value := moverScore(&score{Kind: "mate_plies", Value: 0}, true).Value; value != 1 {
		t.Fatal(value)
	}
}

// The opt-in test uses published model artefacts and the
// same SQLite store across three evaluator configurations.
func TestHybridCacheIsolation(t *testing.T) {
	model := os.Getenv("KCI_MODEL")
	if model == "" {
		t.Skip("Use make test-hybrid-backend with a trained model")
	}
	path := os.Getenv("KCI_ENGINE")
	if path == "" {
		path = "../build/kci"
	}
	ctx := t.Context()
	db, err := openStore(filepath.Join(t.TempDir(), "model-cache.sqlite"))
	if err != nil {
		t.Fatal(err)
	}
	defer db.Close()

	type selection struct {
		path, version string
		valueOnly     bool
	}
	modes := []selection{
		{"", "conventional-1", false},
		{model, "hybrid-value-1", true},
		{model, "hybrid-value-policy-1", false},
	}
	if alternate := os.Getenv("KCI_ALTERNATE_MODEL"); alternate != "" {
		modes = append(modes, selection{alternate, "hybrid-value-policy-1", false})
	}
	config := defaultConfig()
	settings := reviewSettings{config.Profiles["quick"], config.Thresholds}
	for _, mode := range modes {
		client, err := newEngine(path, mode.path, mode.valueOnly)
		if err != nil {
			t.Fatal(err)
		}
		if client.version.Evaluator != mode.version || (client.version.Model == nil) != (mode.path == "") {
			t.Fatalf("Wrong evaluator metadata: %+v", client.version)
		}
		batch, err := client.importPGN(ctx, []byte("1.e4 e5 *"))
		if err != nil {
			t.Fatal(err)
		}
		importID, err := saveImport(ctx, db, batch)
		if err != nil {
			t.Fatal(err)
		}
		id, err := submitJob(ctx, db, "hybrid-test", submitRequest{Import: importID, Profile: "quick"}, settings, config)
		if err != nil {
			t.Fatal(err)
		}
		var game importedGame
		if err := json.Unmarshal(batch.Games[0], &game); err != nil {
			t.Fatal(err)
		}
		queue := newScheduler(db, client)
		result, hit, err := queue.position(ctx, id, game, []string{"e2e4"}, settings.Profile)
		if err != nil || hit || result.Evaluator != mode.version || !sameModel(result.Model, client.version.Model) {
			queue.close()
			t.Fatalf("Cold lookup reused incompatible result: %v, %+v, %v", hit, result, err)
		}
		result, hit, err = queue.position(ctx, id, game, []string{"e2e4"}, settings.Profile)
		queue.close()
		if err != nil || !hit || result.Evaluator != mode.version || !sameModel(result.Model, client.version.Model) {
			t.Fatalf("Warm lookup did not retain versioned result: %v, %+v, %v", hit, result, err)
		}
		t.Logf("Verified independent cold and warm lookups for %s model %v", mode.version, modelIdentity(result.Model))
	}
}

func modelIdentity(id *string) string {
	if id == nil {
		return "none"
	}
	return *id
}
