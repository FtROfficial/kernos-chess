"""Exercise the real loopback service and report local review measurements."""

import json
from pathlib import Path
from selectors import DefaultSelector, EVENT_READ
from statistics import mean
from subprocess import PIPE, Popen
from tempfile import TemporaryDirectory
from time import monotonic, sleep
from urllib.request import Request, urlopen

START = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
GAMES = """[Event "One"]
1.e4 e5 2.Nf3 Nc6 3.Bb5 a6 4.Ba4 Nf6 5.O-O Be7 *

[Event "Broken"]
1.e5 *

[Event "Two"]
1.d4 d5 2.c4 e6 3.Nc3 Nf6 4.Bg5 Be7 5.e3 O-O *

[Event "One repeated"]
1.e4 e5 2.Nf3 Nc6 3.Bb5 a6 4.Ba4 Nf6 5.O-O Be7 *
"""


def exercise(process):
    with DefaultSelector() as selector:
        selector.register(process.stderr, EVENT_READ)
        if not selector.select(8):
            raise RuntimeError("Backend did not report readiness")
    ready = process.stderr.readline().strip()
    address = ready.rpartition("KCI listening on ")[2]
    if not address.startswith("127.0.0.1:"):
        raise RuntimeError(ready)
    root = f"http://{address}/api/v1"

    def request(route, payload=None):
        headers = {"X-KCI-Client": "local-benchmark"}
        if isinstance(payload, dict):
            payload = json.dumps(payload).encode()
            headers["Content-Type"] = "application/json"
        method = "GET" if payload is None else "POST"
        with urlopen(Request(root + route, payload, headers, method=method), timeout=10) as response:
            return json.load(response)

    assert request("/health")["status"] == "ok"
    assert request("/engine/status")["status"] == "ready"

    def live():
        started = monotonic()
        result = request("/engine/move", {"fen": START, "depth": 2})
        assert result["best_move"]
        return (monotonic() - started) * 1000

    idle = [live() for _ in range(3)]
    imported = request("/pgn/import", GAMES.encode())
    assert (imported["detected"], imported["accepted"], imported["rejected"]) == (4, 3, 1)
    start = monotonic()
    job = request("/pgn/review", {"import_id": imported["import_id"], "profile": "standard"})
    path = f'/analysis/jobs/{job["job_id"]}'
    busy = []
    while monotonic() - start < 60:
        status = request(path)
        if status["status"] == "complete":
            break
        assert status["status"] in ("queued", "running"), status
        if status["running_games"] > 0 and len(busy) < 5:
            busy.append(live())
        else:
            sleep(0.02)
    else:
        raise RuntimeError("Review timed out")
    elapsed = monotonic() - start
    results = request(path + "/results")["results"]
    assert len(results) == 3 and busy, (status, busy)
    assert all(len(game["moves"]) == 10 for game in results)
    counts = [game["cache_hits"] for game in results]
    durations = [game["elapsed_ms"] for game in results]
    return {"profile": "standard", "fixtures": 3, "plies_per_game": 10,
            "live_idle_ms": idle, "live_during_review_ms": busy,
            "game_ms": durations, "mean_game_ms": mean(durations),
            "worst_game_ms": max(durations), "batch_seconds": elapsed,
            "queue_games_per_second": len(results) / elapsed,
            "cache_hits_by_game": counts,
            "cache_hit_rate": sum(counts) / sum(len(game["moves"]) + 1 for game in results)}


if __name__ == "__main__":
    with TemporaryDirectory() as directory:
        database = str(Path(directory) / "review.sqlite")
        with Popen(["./build/kci-backend", "-listen", "127.0.0.1:0", "-db", database],
                   stderr=PIPE, text=True) as process:
            try:
                print(json.dumps(exercise(process), indent=2))
            finally:
                process.terminate()
                process.wait(timeout=8)
