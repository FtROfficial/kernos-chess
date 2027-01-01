package main

import (
	"context"
	"database/sql"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"log"
	"net"
	"net/http"
	"os"
	"os/signal"
	"strconv"
	"strings"
	"syscall"
	"time"
)

type application struct {
	db     *sql.DB
	engine *engineClient
	queue  *scheduler
	config configuration
	live   chan struct{}
}

func (a application) routes() http.Handler {
	router := http.NewServeMux()
	router.HandleFunc("GET /api/v1/health", a.health)
	router.HandleFunc("GET /api/v1/engine/status", a.engineStatus)
	router.HandleFunc("POST /api/v1/engine/analyse", a.analyse)
	router.HandleFunc("POST /api/v1/engine/move", a.analyse)
	router.HandleFunc("POST /api/v1/pgn/import", a.importPGN)
	router.HandleFunc("POST /api/v1/pgn/review", a.submit)
	router.HandleFunc("GET /api/v1/analysis/jobs/{id}", a.status)
	router.HandleFunc("GET /api/v1/analysis/jobs/{id}/results", a.results)
	router.HandleFunc("POST /api/v1/analysis/jobs/{id}/cancel", a.cancel)
	return router
}

func respond(w http.ResponseWriter, status int, value any) {
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(status)
	if err := json.NewEncoder(w).Encode(value); err != nil {
		log.Printf("Write response: %v", err)
	}
}

func apiError(w http.ResponseWriter, status int, code, message string) {
	respond(w, status, map[string]any{"error": map[string]string{"code": code, "message": message}})
}

func serviceError(w http.ResponseWriter, err error) {
	var input inputError
	switch {
	case errors.As(err, &input):
		apiError(w, 400, "invalid_request", input.Error())
	case errors.Is(err, sql.ErrNoRows):
		apiError(w, 404, "not_found", "Import or job was not found")
	case errors.Is(err, context.DeadlineExceeded):
		apiError(w, 504, "timeout", "The operation exceeded its time budget")
	default:
		log.Printf("Request failed: %v", err)
		apiError(w, 500, "service_error", "The operation could not be completed")
	}
}

func readJSON(w http.ResponseWriter, r *http.Request, dest any) bool {
	decoder := json.NewDecoder(http.MaxBytesReader(w, r.Body, 1<<20))
	decoder.DisallowUnknownFields()
	if err := decoder.Decode(dest); err != nil || decoder.Decode(new(any)) != io.EOF {
		apiError(w, 400, "invalid_json", "Expected one valid JSON object")
		return false
	}
	return true
}

func (a application) health(w http.ResponseWriter, r *http.Request) {
	if err := a.db.PingContext(r.Context()); err != nil {
		apiError(w, 503, "storage_unavailable", "The job store is unavailable")
		return
	}
	respond(w, 200, map[string]string{"status": "ok"})
}

func (a application) engineStatus(w http.ResponseWriter, r *http.Request) {
	var reviewActive int
	if err := a.db.QueryRowContext(r.Context(), "SELECT count(*) FROM tasks WHERE state='running'").Scan(&reviewActive); err != nil {
		serviceError(w, err)
		return
	}
	if _, err := os.Stat(a.engine.path); err != nil {
		apiError(w, 503, "engine_unavailable", "The engine executable is unavailable")
		return
	}
	respond(w, 200, map[string]any{"status": "ready", "engine_version": a.engine.version.Engine,
		"evaluator_version": a.engine.version.Evaluator, "model_version": a.engine.version.Model, "live_active": len(a.live),
		"live_workers": cap(a.live), "review_active": reviewActive, "review_workers": a.config.ReviewWorkers})
}

func (a application) analyse(w http.ResponseWriter, r *http.Request) {
	var request searchRequest
	if !readJSON(w, r, &request) {
		return
	}
	if request.Depth == 0 {
		request.Depth = 4
	}
	if request.Nodes == 0 {
		request.Nodes = 50000
	}
	if request.FEN == "" || request.Depth < 1 || request.Depth > 64 ||
		request.Nodes < 1 || request.Nodes > 250000 || request.MoveTime < 0 || request.MoveTime > 5000 ||
		len(request.Moves) > 4096 {
		apiError(w, 400, "invalid_limits", "Supply a FEN and search limits within the documented bounds")
		return
	}
	ctx, cancel := context.WithTimeout(r.Context(), 6*time.Second)
	defer cancel()
	select {
	case a.live <- struct{}{}:
		defer func() { <-a.live }()
	case <-ctx.Done():
		serviceError(w, ctx.Err())
		return
	}
	result, err := a.engine.run(ctx, request)
	if err != nil {
		serviceError(w, err)
		return
	}
	respond(w, 200, result)
}

func (a application) importPGN(w http.ResponseWriter, r *http.Request) {
	body, err := io.ReadAll(http.MaxBytesReader(w, r.Body, pgnLimit))
	if err != nil {
		var limit *http.MaxBytesError
		if errors.As(err, &limit) {
			apiError(w, 413, "pgn_too_large", "PGN exceeds 16 MiB")
			return
		}
		apiError(w, 400, "invalid_body", "Could not read the PGN body")
		return
	}
	ctx, cancel := context.WithTimeout(r.Context(), 30*time.Second)
	defer cancel()
	batch, err := a.engine.importPGN(ctx, body)
	if err != nil {
		serviceError(w, err)
		return
	}
	id, err := saveImport(ctx, a.db, batch)
	if err != nil {
		serviceError(w, err)
		return
	}
	respond(w, 201, struct {
		ID int64 `json:"import_id"`
		imported
	}{id, batch})
}

func (a application) submit(w http.ResponseWriter, r *http.Request) {
	var request submitRequest
	if !readJSON(w, r, &request) {
		return
	}
	if request.Profile == "" {
		request.Profile = "standard"
	}
	profile, ok := a.config.Profiles[request.Profile]
	owner := strings.TrimSpace(r.Header.Get("X-KCI-Client"))
	if owner == "" {
		owner = "local"
	}
	if !ok || request.Import < 1 || len(owner) > 80 {
		apiError(w, 400, "invalid_review", "Supply an import ID, a known profile and a short client label")
		return
	}
	id, err := submitJob(r.Context(), a.db, owner, request, reviewSettings{profile, a.config.Thresholds}, a.config)
	if err != nil {
		serviceError(w, err)
		return
	}
	w.Header().Set("Location", fmt.Sprintf("/api/v1/analysis/jobs/%d", id))
	respond(w, 202, map[string]any{"job_id": id, "status": "queued"})
}

func jobID(w http.ResponseWriter, r *http.Request) (int64, bool) {
	id, err := strconv.ParseInt(r.PathValue("id"), 10, 64)
	if err != nil || id < 1 {
		apiError(w, 400, "invalid_job_id", "Expected a positive job ID")
		return 0, false
	}
	return id, true
}

func (a application) status(w http.ResponseWriter, r *http.Request) {
	id, ok := jobID(w, r)
	if !ok {
		return
	}
	status, err := describeJob(r.Context(), a.db, id)
	if err != nil {
		serviceError(w, err)
		return
	}
	respond(w, 200, status)
}

func (a application) results(w http.ResponseWriter, r *http.Request) {
	id, ok := jobID(w, r)
	if !ok {
		return
	}
	var found int
	if err := a.db.QueryRowContext(r.Context(), "SELECT 1 FROM jobs WHERE id=?", id).Scan(&found); err != nil {
		serviceError(w, err)
		return
	}
	results, err := finishedResults(r.Context(), a.db, id)
	if err != nil {
		serviceError(w, err)
		return
	}
	respond(w, 200, map[string]any{"job_id": id, "results": results})
}

func (a application) cancel(w http.ResponseWriter, r *http.Request) {
	id, ok := jobID(w, r)
	if !ok {
		return
	}
	if err := cancelJob(r.Context(), a.db, id); err != nil {
		serviceError(w, err)
		return
	}
	a.queue.interrupt(id)
	a.status(w, r)
}

func runService() error {
	address := flag.String("listen", "127.0.0.1:8080", "Loopback address")
	path := flag.String("db", "build/kci.sqlite", "SQLite file")
	enginePath := flag.String("engine", "./build/kci", "Native KCI executable")
	configPath := flag.String("config", "", "Optional JSON settings")
	modelPath := flag.String("model", "", "Optional native KCI model file")
	valueOnly := flag.Bool("value-only", false, "Use the model value without policy ordering")
	flag.Parse()
	host, _, err := net.SplitHostPort(*address)
	if err != nil || !net.ParseIP(host).IsLoopback() {
		return errors.New("Use a numeric loopback listen address")
	}
	config := defaultConfig()
	if *configPath != "" {
		data, err := os.ReadFile(*configPath)
		if err != nil {
			return err
		}
		decoder := json.NewDecoder(strings.NewReader(string(data)))
		decoder.DisallowUnknownFields()
		if err := decoder.Decode(&config); err != nil {
			return err
		}
		if decoder.Decode(new(any)) != io.EOF {
			return errors.New("Expected one JSON configuration")
		}
	}
	if err := config.validate(); err != nil {
		return err
	}
	engine, err := newEngine(*enginePath, *modelPath, *valueOnly)
	if err != nil {
		return err
	}
	db, err := openStore(*path)
	if err != nil {
		return err
	}
	defer db.Close()
	queue := newScheduler(db, engine)
	queue.start(config.ReviewWorkers)
	defer queue.close()

	app := application{db, engine, queue, config, make(chan struct{}, config.LiveWorkers)}
	server := &http.Server{Addr: *address, Handler: app.routes(), ReadHeaderTimeout: 5 * time.Second,
		ReadTimeout: 30 * time.Second, WriteTimeout: 40 * time.Second, IdleTimeout: 30 * time.Second}
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	go func() {
		<-ctx.Done()
		shutdown, cancel := context.WithTimeout(context.Background(), 5*time.Second)
		defer cancel()
		if err := server.Shutdown(shutdown); err != nil {
			server.Close()
		}
	}()
	listener, err := net.Listen("tcp", *address)
	if err != nil {
		return err
	}
	log.Printf("KCI listening on %s", listener.Addr())
	if err := server.Serve(listener); !errors.Is(err, http.ErrServerClosed) {
		return err
	}
	return nil
}

func main() {
	if err := runService(); err != nil {
		log.Fatal(err)
	}
}
