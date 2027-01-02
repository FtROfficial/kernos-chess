"""Run the pinned Stockfish teacher over a bounded UCI session."""

from queue import Empty, Queue
import re
from subprocess import DEVNULL, PIPE, Popen, TimeoutExpired
from threading import Thread
from time import monotonic


VERSION = "Stockfish 17.1"
THREADS = 1
HASH_MIB = 32
MULTIPV = 3
MOVE = re.compile(r"[a-h][1-8][a-h][1-8][qrbn]?\Z")


class Teacher:
    def __init__(self, path, expected=VERSION, lines=MULTIPV, *, isolate_signals=False):
        self.path = path
        self.expected = expected
        self.multipv = lines
        self.version = None
        self.isolate_signals = isolate_signals
        self.process = None
        self.lines = Queue()
        self.reader = None

    def __enter__(self):
        self.process = Popen([self.path], stdin=PIPE, stdout=PIPE,
                             stderr=DEVNULL, text=True, encoding="utf-8",
                             start_new_session=self.isolate_signals)
        self.reader = Thread(target=self._read, daemon=True)
        self.reader.start()
        try:
            self._send("uci")
            replies = self._until("uciok", 10)
            names = [line.removeprefix("id name ") for line in replies if line.startswith("id name ")]
            if len(names) != 1 or not names[0].startswith("Stockfish "):
                raise ValueError("Expected a Stockfish UCI executable")
            self.version = names[0]
            if self.expected is not None and self.version != self.expected:
                raise ValueError(f"Expected {self.expected}, got {self.version}")
            self._send(f"setoption name Threads value {THREADS}")
            self._send(f"setoption name Hash value {HASH_MIB}")
            self._send(f"setoption name MultiPV value {self.multipv}")
            self._send("isready")
            self._until("readyok", 10)
        except BaseException:
            self.__exit__(None, None, None)
            raise
        return self

    def __exit__(self, *_):
        if self.process.poll() is None:
            try:
                self._send("quit")
                self.process.wait(timeout=2)
            except (BrokenPipeError, TimeoutExpired):
                # Shutdown may race a child exiting from an error.
                pass
            if self.process.poll() is None:
                self.process.kill()
        self.process.wait()
        self.reader.join(timeout=2)
        self.process.stdin.close()
        self.process.stdout.close()

    def _read(self):
        for line in self.process.stdout:
            self.lines.put(line.strip())
        self.lines.put(None)

    def _send(self, command):
        self.process.stdin.write(command + "\n")
        self.process.stdin.flush()

    def _until(self, prefix, timeout):
        finish = monotonic() + timeout
        replies = []
        while monotonic() < finish:
            try:
                line = self.lines.get(timeout=max(0, finish - monotonic()))
            except Empty as error:
                raise TimeoutError(f"Teacher timed out waiting for {prefix}") from error
            if line is None:
                raise RuntimeError(f"Teacher exited before {prefix}")
            if line.split()[:1] == [prefix]:
                return replies if prefix != "bestmove" else (replies, line)
            replies.append(line)
        raise TimeoutError(f"Teacher timed out waiting for {prefix}")

    def reset(self):
        self._send("ucinewgame")
        self._send("isready")
        self._until("readyok", 10)

    def best_move(self, fen, moves, milliseconds):
        suffix = " moves " + " ".join(moves) if moves else ""
        self._send("position fen " + fen + suffix)
        self._send(f"go movetime {milliseconds}")
        _, reply = self._until("bestmove", 10 + milliseconds / 1000)
        return reply.split()[1]

    def label(self, fen, moves, legal, depth):
        # Clear previous search state so an uninterrupted and
        # a resumed run use the same starting conditions.
        self._send("ucinewgame")
        self._send("setoption name Clear Hash")
        self._send("isready")
        self._until("readyok", 10)
        suffix = " moves " + " ".join(moves) if moves else ""
        self._send("position fen " + fen + suffix)
        self._send(f"go depth {depth}")
        replies, best_line = self._until("bestmove", max(30, (depth - 14) * 60))
        best = best_line.split()[1]
        if best not in legal:
            raise ValueError(f"Teacher returned an illegal best move {best}")

        at_depth = {}
        for line in replies:
            if not line.startswith("info depth "):
                continue
            tokens = line.split()
            if "lowerbound" in tokens or "upperbound" in tokens:
                continue
            if "pv" not in tokens or "score" not in tokens or "multipv" not in tokens:
                continue
            index = tokens.index("score")
            unit, value = tokens[index + 1:index + 3]
            if unit not in ("cp", "mate"):
                continue
            pv = tokens[tokens.index("pv") + 1:]
            if not pv or pv[0] not in legal or not all(MOVE.fullmatch(move) for move in pv):
                raise ValueError("Teacher returned an invalid principal variation")
            achieved = int(tokens[tokens.index("depth") + 1])
            rank = int(tokens[tokens.index("multipv") + 1])
            nodes = int(tokens[tokens.index("nodes") + 1])
            at_depth.setdefault(achieved, {})[rank] = {
                "move": pv[0], "pv": pv, "depth": achieved, "nodes": nodes,
                "score": {"kind": "centipawns" if unit == "cp" else "mate_moves",
                          "value": int(value), "perspective": "side_to_move"},
            }

        size = min(self.multipv, len(legal))
        ranks = list(range(1, size + 1))
        for achieved in sorted(at_depth, reverse=True):
            lines = at_depth[achieved]
            if all(rank in lines for rank in ranks) and lines[1]["move"] == best:
                candidates = [lines[rank] for rank in ranks]
                if len({item["move"] for item in candidates}) == size:
                    return best, candidates
        raise ValueError("Teacher returned no complete exact MultiPV iteration")
