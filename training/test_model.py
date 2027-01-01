"""Verify a trained checkpoint through the native engine and its UCI session."""

from concurrent.futures import ThreadPoolExecutor
import json
import math
from pathlib import Path
import struct
from subprocess import run
import sys
from tempfile import TemporaryDirectory
import zlib

from model import Model, RESIDUAL_CP, action, environment, features_and_baseline, torch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "engine" / "tests"))
from uci import Engine


START = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
POSITIONS = (
    START,
    "r3k2r/8/8/8/8/8/8/R3K2R b KQkq - 33 20",
    "4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 2",
    "k7/8/8/r4pPK/8/8/8/8 w - f6 0 2",
    "4k3/P7/8/8/8/8/8/4K3 w - - 0 1",
    "4k3/8/8/8/8/8/p7/4K3 b - - 0 1",
)
MATE = "7k/8/5KQ1/8/8/8/8/8 w - - 0 1"


def request(executable, command, fen, *flags):
    child = run([executable, command, "--fen", fen, *map(str, flags)],
                check=True, text=True, capture_output=True, timeout=10)
    assert not child.stderr
    return json.loads(child.stdout)


def assert_invalid(executable, model):
    reply = run([executable, "analyse", "--fen", START, "--model", str(model)],
                text=True, capture_output=True, timeout=10)
    assert reply.returncode == 1 and not reply.stdout, reply
    assert json.loads(reply.stderr)["error"]["code"] == "invalid_model", reply.stderr


def model_parity(executable, weight_file, checkpoint):
    environment(42)
    model = Model()
    model.load_state_dict(torch.load(checkpoint, weights_only=True, map_location="cpu")["best"])
    model.eval()
    for fen in POSITIONS:
        native = request(executable, "evaluate", fen, "--model", weight_file)
        features, baseline = features_and_baseline(fen, native["moves"])
        native_features = dict(native["features"])
        assert all(math.isclose(val, native_features.get(index, 0), abs_tol=1e-7)
                   for index, val in enumerate(features)), fen
        assert baseline == native["conventional_cp"]
        with torch.no_grad():
            residual, policy = model(torch.tensor(features))
        assert math.isclose(residual.item(), native["residual"], abs_tol=1e-5), fen
        projected_cp = baseline + int(round(residual.clamp(-1, 1).item() * RESIDUAL_CP))
        assert abs(native["centipawns"] - projected_cp) <= 1, fen
        active = fen.split()[1]
        for move, actual in native["moves"].items():
            expected = policy[list(action(move, active))].sum().item()
            assert math.isclose(expected, actual, abs_tol=1e-4), (fen, move, expected, actual)
        fallback = request(executable, "evaluate", fen)
        assert fallback["model_version"] is None and fallback["centipawns"] == baseline
        value_only = request(executable, "evaluate", fen, "--model", weight_file, "--value-only")
        assert value_only["centipawns"] == native["centipawns"] and not any(value_only["moves"].values())

    white = request(executable, "evaluate", POSITIONS[2])
    pinned = request(executable, "evaluate", POSITIONS[3])
    assert 775 in dict(white["features"]) and not any(772 <= i < 780 for i, _ in pinned["features"])
    start_policy = request(executable, "evaluate", START, "--model", weight_file)["moves"]
    assert len(set(start_policy.values())) > 1
    print("PASS feature, baseline, residual and policy parity on six native positions")


def failure_paths(executable, model):
    binary = model.read_bytes()
    with TemporaryDirectory() as directory:
        folder = Path(directory)
        assert_invalid(executable, folder / "missing.kci")
        invalid = folder / "invalid.kci"
        for content in (binary[:-1], binary + b"x", binary[:-1] + bytes([binary[-1] ^ 1])):
            invalid.write_bytes(content)
            assert_invalid(executable, invalid)
        # A valid checksum still cannot authorise a NaN weight.
        payload = binary[12:76] + struct.pack("<f", float("nan")) + binary[80:]
        invalid.write_bytes(binary[:8] + struct.pack("<I", zlib.crc32(payload)) + payload)
        assert_invalid(executable, invalid)
    print("PASS missing, truncated, oversized, corrupt and non-finite model handling")


def check_search(executable, model, model_id):
    engine = Engine(executable)
    observed_policy = False
    try:
        engine.send("uci")
        for prefix in ("id name ", "id author ", "option name EvalFile ",
                       "option name UsePolicy ", "uciok"):
            engine.receive(prefix)
        for mode, options in (("conventional-1", ()),
                              ("hybrid-value-1", ("--model", model, "--value-only")),
                              ("hybrid-value-policy-1", ("--model", model))):
            if options:
                engine.send(f"setoption name EvalFile value {model}")
                engine.receive("info string Evaluator hybrid-")
                policy = str(mode == "hybrid-value-policy-1").lower()
                engine.send(f"setoption name UsePolicy value {policy}")
                response = engine.receive(f"info string Evaluator {mode} ")
                assert response[-1] == model_id
            for fen in (START, POSITIONS[1], MATE):
                result = request(executable, "analyse", fen, "--depth", "3", *options)
                assert result["evaluator_version"] == mode and result["model_version"] == (
                    model_id if options else None)
                engine.send("position fen " + fen)
                info, best = engine.search("go depth 3")
                assert best == result["best_move"]
                assert info[info.index("pv") + 1:] == result["principal_variation"]
                score = result["score"]
                signed = score["value"]
                expected = (["cp", str(signed)] if score["kind"] == "centipawns" else
                            ["mate", str(((abs(signed) + 1) // 2) * (-1 if signed < 0 else 1))])
                assert info[info.index("score") + 1:][:2] == expected
                request(executable, "analyse", fen, "--nodes", "0", "--moves",
                        *result["principal_variation"])
                if mode == "hybrid-value-policy-1":
                    without = request(executable, "analyse", fen, "--depth", "3",
                                      "--model", model, "--value-only")
                    observed_policy |= (result["nodes"], result["principal_variation"]) != (
                        without["nodes"], without["principal_variation"])

            limited = request(executable, "analyse", START, "--nodes", "1", *options)
            assert limited["nodes"] == 1 and limited["termination_reason"] == "node_limit"
        assert observed_policy, "Policy had no observed effect on the search"

        engine.send(f"setoption name EvalFile value {model.parent / 'missing.kci'}")
        engine.receive("info string Model rejected: ")
        engine.send("position startpos")
        _, best = engine.search("go depth 3")
        assert best == request(executable, "analyse", START, "--depth", "3",
                               "--model", model)["best_move"]
        engine.send("go infinite")
        engine.send("isready")
        engine.receive("readyok", timeout=1)
        engine.send("stop")
        engine.receive("info depth ", timeout=1)
        assert engine.receive("bestmove ", timeout=1)[1] != "0000"
        jobs = [
            (START, ()), (START, ("--model", model, "--value-only")),
            (POSITIONS[1], ("--model", model)), (MATE, ("--model", model)),
        ]
        expected = [request(executable, "analyse", fen, "--depth", "3", *flags)
                    for fen, flags in jobs]
        with ThreadPoolExecutor(max_workers=4) as pool:
            trials = [pool.submit(request, executable, "analyse", fen, "--depth", "3", *flags)
                      for fen, flags in jobs]
            for trial, baseline in zip(trials, expected, strict=True):
                actual = trial.result()
                for field in ("evaluator_version", "model_version", "score",
                              "best_move", "principal_variation", "nodes"):
                    assert actual[field] == baseline[field], field
        print("PASS hybrid UCI cancellation and concurrent mode isolation")
        engine.send("setoption name EvalFile value <empty>")
        engine.receive("info string Evaluator conventional-1")
        engine.send("quit")
        assert engine.process.wait(timeout=3) == 0
    finally:
        engine.close()
    print("PASS trained model UCI demonstration, three-mode search parity and fallback")


if __name__ == "__main__":
    executable, model, checkpoint = sys.argv[1:]
    model = Path(model).resolve()
    header = json.loads((model.parent / "manifest.json").read_text())
    model_parity(executable, model, checkpoint)
    failure_paths(executable, model)
    check_search(executable, model, header["model_version"])
