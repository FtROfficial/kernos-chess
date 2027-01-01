"""Exercise a real UCI process with independently bounded reads."""

from queue import Empty, Queue
from subprocess import PIPE, Popen
from threading import Thread
from time import monotonic
import sys


class Engine:
    def __init__(self, executable):
        self.process = Popen([executable], stdin=PIPE, stdout=PIPE, text=True)
        self.lines = Queue()
        self.reader = Thread(target=self._read, daemon=True)
        self.reader.start()

    def _read(self):
        for line in self.process.stdout:
            self.lines.put(line.rstrip("\n"))
        self.lines.put(None)

    def send(self, command):
        print(f"> {command}")
        self.process.stdin.write(command + "\n")
        self.process.stdin.flush()

    def receive(self, prefix, timeout=3.0):
        try:
            line = self.lines.get(timeout=timeout)
        except Empty as error:
            raise AssertionError(f"Timed out waiting for {prefix}") from error
        print(f"< {line}")
        assert line is not None and line.startswith(prefix), (prefix, line)
        return line.split()

    def search(self, command):
        self.send(command)
        return self.receive("info depth "), self.receive("bestmove ")[1]

    def close(self):
        if self.process.poll() is None:
            self.process.kill()
        self.process.wait(timeout=3)
        self.reader.join(timeout=3)
        self.process.stdin.close()
        self.process.stdout.close()


def value(info, field):
    return int(info[info.index(field) + 1])


def test(executable):
    engine = Engine(executable)
    try:
        engine.send("uci")
        engine.receive("id name Kernos Chess Intelligence")
        engine.receive("id author ")
        engine.receive("option name EvalFile ")
        engine.receive("option name UsePolicy ")
        engine.receive("uciok")
        engine.send("isready")
        engine.receive("readyok")
        engine.send("position startpos moves e2e4 e7e5")
        info, first = engine.search("go depth 2")
        assert value(info, "depth") == 2 and info[info.index("pv") + 1] == first
        engine.send("position startpos moves e2e4 e7e3")
        engine.receive("info string Invalid move at ply 2")
        _, second = engine.search("go depth 2")
        assert first == second, (first, second)

        engine.send("go depth 0")
        engine.receive("info string Invalid or unsupported go limits")
        engine.send("ucinewgame")
        info, best = engine.search("go nodes 30")
        assert value(info, "nodes") == 30 and best != "0000"

        started = monotonic()
        info, best = engine.search("go movetime 50")
        assert best != "0000" and value(info, "time") <= 300, info
        assert monotonic() - started <= 1.0
        engine.send("go infinite")
        engine.send("isready")
        engine.receive("readyok", timeout=1)
        engine.send("stop")
        engine.receive("info depth ", timeout=1)
        assert engine.receive("bestmove ", timeout=1)[1] != "0000"
        engine.send("isready")
        engine.receive("readyok")

        engine.send("position fen 7k/8/5KQ1/8/8/8/8/8 w - - 0 1")
        info, best = engine.search("go depth 3")
        assert info[info.index("score") + 1:][:2] == ["mate", "1"] and best != "0000"
        engine.send("position fen 7k/6Q1/6K1/8/8/8/8/8 b - - 0 1")
        _, best = engine.search("go depth 1")
        assert best == "0000"
        # A terminal position in infinite mode still waits
        # for stop and lets the GUI check readiness first.
        engine.send("go infinite")
        engine.send("isready")
        engine.receive("readyok", timeout=1)
        engine.send("quit")
        engine.receive("info depth ", timeout=1)
        assert engine.receive("bestmove ", timeout=1)[1] == "0000"
        assert engine.process.wait(timeout=3) == 0
    finally:
        engine.close()


if __name__ == "__main__":
    test(sys.argv[1])
