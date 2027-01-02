"""Prepare local data, resume training and benchmark each published epoch."""

import argparse
from contextlib import contextmanager
import fcntl
import itertools
import json
import os
from pathlib import Path
from shutil import copyfile, which
import signal
import subprocess
import sys

from dataset import atomic_write, binary_digest, check, digest, encode, validate
from teacher import Teacher

HERE = Path(__file__).resolve().parent
ENGINE = "./build/kci"
START = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
OPENINGS = (("e2e4", "e7e5"), ("d2d4", "d7d5"), ("c2c4", "e7e5"), ("g1f3", "d7d5"))
MODES = {"conventional": (), "value": ("--value-only",),
         "policy": ("--policy-only",), "hybrid": ()}
interrupted = None


def request_stop(signum, _frame):
    global interrupted
    interrupted = interrupted or signum


def probe(*command):
    try:
        return subprocess.check_output(command, text=True, stderr=subprocess.DEVNULL, timeout=3).strip()
    except (OSError, subprocess.SubprocessError):
        return ""


def enter_python(interpreter, requested):
    if not interpreter:
        return
    managed = interpreter == "auto"
    nvidia = managed and requested in ("auto", "cuda") and probe(
        "nvidia-smi", "--query-gpu=name", "--format=csv,noheader")
    if managed:
        # Keep the accelerator build independent of the
        # existing CPU environment used by Stage H.
        interpreter = "build/model-venv-cuda/bin/python" if nvidia else "build/model-venv/bin/python"
    resolved = which(interpreter)
    if resolved is None and managed:
        path = Path(interpreter).absolute()
        subprocess.run([sys.executable, "-m", "venv", path.parent.parent], check=True)
        resolved = str(path)
    check(resolved, f"Training Python interpreter is unavailable: {interpreter}")
    has_torch = "from importlib.util import find_spec; print(find_spec('torch') is not None)"
    if managed and probe(resolved, "-c", has_torch) != "True":
        install = [resolved, "-m", "pip", "install", "--disable-pip-version-check"]
        if nvidia:
            package = ["--index-url", "https://download.pytorch.org/whl/cu132", "torch==2.16.0+cu132"]
        else:
            package = ["--index-url", "https://download.pytorch.org/whl/cpu", "-r", HERE / "requirements-model.txt"]
        subprocess.run([*install, *package], check=True)
    os.execv(resolved, [resolved, "-B", str(Path(__file__).resolve()), *sys.argv[1:], "--python", ""])


def accelerator(torch, requested):
    if requested == "cpu":
        return "cpu"
    if requested in ("auto", "npu"):
        # An NPU runtime belongs to the separately provisioned
        # interpreter for that device.
        try:
            import torch_npu  # noqa: F401  Registers the PyTorch NPU backend.
        except ImportError:
            pass
    candidates = ("cuda", "xpu", "npu", "mps") if requested == "auto" else (requested,)
    for name in candidates:
        backend = getattr(torch.backends if name == "mps" else torch, name, None)
        if backend is not None and backend.is_available():
            return name
    check(requested == "auto", f"Requested accelerator is unavailable: {requested}")
    return "cpu"


def capacities(torch, device):
    cpu = probe("nproc")
    threads = int(cpu) if cpu.isdecimal() else (os.cpu_count() or 1)
    try:
        quota, period = Path("/sys/fs/cgroup/cpu.max").read_text().split()
        if quota != "max":
            threads = min(threads, max(1, int(quota) // int(period)))
    except (OSError, ValueError):
        pass
    available = next((int(line.split()[-1]) for line in probe("free", "-b").splitlines()
                      if line.startswith("Mem:")), 1 << 30)
    try:
        limit = Path("/sys/fs/cgroup/memory.max").read_text().strip()
        if limit != "max":
            used = int(Path("/sys/fs/cgroup/memory.current").read_text())
            available = min(available, max(0, int(limit) - used))
    except (OSError, ValueError):
        pass
    if device == "cuda":
        available = min(available, torch.cuda.mem_get_info()[0])
    # The conservative memory allowance covers transient
    # tensors and Python objects while decoding a batch.
    batch = max(1, min(512, max(16, threads * 16), available // (8 << 20)))
    return threads, batch


def command(arguments, **options):
    # A signal to Make may arrive while the corpus generator
    # owns several teacher workers. Keep them in one group.
    with subprocess.Popen(arguments, start_new_session=True, **options) as process:
        while not interrupted:
            try:
                status = process.wait(timeout=0.2)
                if status:
                    raise subprocess.CalledProcessError(status, arguments)
                return True
            except subprocess.TimeoutExpired:
                pass
        try:
            os.killpg(process.pid, signal.SIGTERM)
        except ProcessLookupError:
            pass
        try:
            process.wait(timeout=2)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            process.wait()
        return False


def prepare_data(args, stockfish, teacher_version, threads):
    if interrupted:
        return None
    data = args.models / "data"
    data.mkdir(exist_ok=True)
    dataset = data / "dataset"
    if dataset.exists():
        return dataset
    sources = []
    if args.pgn:
        for index, path in enumerate(args.pgn):
            destination = data / f"source-{index + 1:03}.pgn"
            # Keep team-supplied input available even after its original path moves.
            if not destination.is_file():
                staging = destination.with_suffix(".tmp")
                copyfile(path, staging)
                staging.replace(destination)
            check(binary_digest(path) == binary_digest(destination), f"Existing source differs: {destination}")
            sources.append(destination)
    else:
        sources = sorted(data.glob("source-*.pgn")) or sorted(data.glob("*.pgn"))
    if not sources:
        pgn = data / "games.pgn"
        staging = pgn.with_suffix(".tmp")
        with staging.open("wb") as output:
            for offset in range(0, args.games, 256):
                if not command(["./build/kci-corpus", str(args.seed + offset),
                                str(min(256, args.games - offset)), "64"], stdout=output):
                    return None
        staging.replace(pgn)
        sources.append(pgn)
    positions = data / "endgames.jsonl"
    if not positions.exists() and not command([sys.executable, "-B", HERE / "dataset.py", "fixtures",
                                               "--output", positions, "--count", str(args.endgames),
                                               "--seed", str(args.seed)]):
        return None
    label_engine = data / "label-engine"
    if not label_engine.exists():
        atomic_write(label_engine, Path(ENGINE).read_bytes())
    label_engine.chmod(0o755)
    arguments = [sys.executable, "-B", HERE / "dataset.py", "generate",
                 "--engine", label_engine, "--stockfish", stockfish, "--teacher-version", teacher_version,
                 "--positions", positions, "--output", dataset, "--version", "kci-training",
                 "--phase-balance", "--tactical-balance", "--seed", str(args.seed),
                 "--depth", str(args.depth), "--sample-limit", str(args.labels),
                 "--workers", str(min(threads, 8))]
    for path in sources:
        arguments.extend(["--pgn", path])
    return dataset if command(arguments) else None


def analyse(fen, moves, model=None, mode="conventional", milliseconds=None):
    action = "evaluate" if milliseconds is None else "analyse"
    argv = [ENGINE, action, "--fen", fen]
    if milliseconds is not None:
        argv += ["--movetime", str(milliseconds)]
    if mode != "conventional":
        argv += ["--model", model, *MODES[mode]]
    if moves:
        argv += ["--moves", *moves]
    timeout = 12 + (milliseconds or 0) / 1000
    return json.loads(subprocess.check_output(argv, timeout=timeout, start_new_session=True))


def benchmark(args, stockfish, version, epoch, snapshot, identity, loss, held_out):
    directory = args.models / "benchmarks"
    report = directory / f"epoch-{epoch:06}.json"
    if report.exists():
        return True
    setup = {"stockfish_version": version, "stockfish_sha256": binary_digest(stockfish),
             "engine_sha256": binary_digest(ENGINE), "time_ms": args.benchmark_ms,
             "max_plies": args.benchmark_plies, "openings": OPENINGS[:args.benchmark_pairs],
             "modes": tuple(MODES)}
    # Identify the fixed suite in each report. Changing
    # engines or budgets can start a new series in place.
    suite_id = digest(encode(setup))
    suite = directory / f"suite-{suite_id}.json"
    if not suite.exists():
        atomic_write(suite, encode(setup))
    played = []
    with Teacher(stockfish, expected=version, lines=1, isolate_signals=True) as teacher:
        for mode, opening, colour in itertools.product(MODES, setup["openings"], ("w", "b")):
            teacher.reset()
            moves = list(opening)
            status = analyse(START, moves)
            for _ in range(args.benchmark_plies):
                if interrupted:
                    return False
                if status["game_result"] != "*":
                    break
                active = status["fen"].split()[1]
                if colour == active:
                    move = analyse(START, moves, snapshot, mode, args.benchmark_ms)["best_move"]
                else:
                    move = teacher.best_move(START, moves, args.benchmark_ms)
                check(move in status["moves"], f"Illegal {mode} or Stockfish benchmark move: {move}")
                moves.append(move)
                status = analyse(START, moves)
            played.append({"mode": mode, "kci_colour": colour, "opening": opening,
                           "moves": moves, "result": status["game_result"],
                           "capped": status["game_result"] == "*"})
    totals = {mode: {key: 0 for key in ("wins", "losses", "draws", "capped")} for mode in MODES}
    for game in played:
        result = game["result"]
        key = "capped" if game["capped"] else "draws" if result == "1/2-1/2" else (
            "wins" if (result == "1-0") == (game["kci_colour"] == "w") else "losses")
        totals[game["mode"]][key] += 1
    atomic_write(report, encode({"epoch": epoch, "model_version": identity,
                                "weights_sha256": binary_digest(snapshot), "training_loss": loss,
                                "suite_sha256": suite_id, "held_out": held_out,
                                "settings": setup, "matches": played, "totals": totals}))
    print(f"Epoch {epoch} Stockfish benchmark: {json.dumps(totals, sort_keys=True)}", flush=True)
    return True


@contextmanager
def training_rows(dataset):
    # Keep one byte offset per record. Only a batch of dense
    # input tensors is resident at any one time.
    with (dataset / "train.jsonl").open("rb") as source:
        offsets = []
        while True:
            offset = source.tell()
            if not source.readline():
                break
            offsets.append(offset)
        check(offsets, "Training split is empty")

        def fetch(indices):
            result = []
            for index in indices:
                source.seek(offsets[index])
                result.append(json.loads(source.readline()))
            return result

        yield len(offsets), fetch


def run_training(args, stockfish, version, threads, batch, device, dataset):
    from model import Model, encode_rows, loss_at, metrics, native_export, save_checkpoint, torch

    torch.set_num_threads(threads)
    torch.set_num_interop_threads(1)
    torch.manual_seed(args.seed)
    model = Model().to(device)
    optimiser = torch.optim.AdamW(model.parameters(), lr=1e-3, weight_decay=1e-4)
    checkpoint = args.models / "ckpoints" / "latest.pt"
    benchmarks = args.models / "benchmarks"
    epoch, cursor, batches, loss_total = 0, 0, 0, 0.0
    dataset_id = digest(encode(validate(dataset)))
    candidates = sorted(checkpoint.parent.glob("*.pt"), key=lambda file: file.stat().st_mtime_ns)
    previous = checkpoint if checkpoint.exists() else (candidates[-1] if candidates else None)
    if previous:
        saved = torch.load(previous, map_location="cpu", weights_only=True)
        model.load_state_dict(saved.get("weights", saved.get("state_dict", saved)))
        if saved.get("trainer") == "kci-continuous-1":
            epoch, cursor, batches, loss_total = (saved[key] for key in ("epoch", "cursor", "batches", "loss_total"))
            check(not cursor or (saved["dataset"] == dataset_id and saved["seed"] == args.seed),
                  "Finish the interrupted epoch with its original seed and dataset")
            optimiser.load_state_dict(saved["optimiser"])
        print(f"Resuming {previous} after {epoch} epochs at row {cursor}", flush=True)
    elif (args.models / "latest.kci").is_file():
        check(False, "A native model exists but its training checkpoint is missing")

    def publish():
        state = {"trainer": "kci-continuous-1", "epoch": epoch, "cursor": cursor, "batches": batches,
                 "loss_total": loss_total, "dataset": dataset_id, "seed": args.seed,
                 "torch": str(torch.__version__), "device": device, "batch": batch, "threads": threads,
                 "weights": model.state_dict(), "optimiser": optimiser.state_dict()}
        save_checkpoint(checkpoint, state)
        identity, artefact = native_export(model)
        atomic_write(args.models / "latest.kci", artefact)
        atomic_write(args.models / "latest.json", encode({"epoch": epoch, "cursor": cursor,
                     "model_version": identity, "weights_sha256": digest(artefact), "dataset": dataset_id}))
        return identity, artefact

    def on_device(rows):
        for field in ("features", "actions", "mask", "target_policy", "target_value", "value_mask"):
            setattr(rows, field, getattr(rows, field).to(device))
        return rows

    def benchmark_pending(identity, artefact, loss):
        snapshot = benchmarks / f"epoch-{epoch:06}.kci"
        if not snapshot.exists():
            atomic_write(snapshot, artefact)
        check(binary_digest(snapshot) == digest(artefact), "Benchmark snapshot differs from the checkpoint")
        # Sample the fixed, hash-sorted test shard without
        # depending on the training shuffle or batch size.
        with (dataset / "test.jsonl").open("rb") as source:
            rows = [json.loads(line) for line in itertools.islice(source, 128)]
        held_out = {"dataset_sha256": dataset_id, "split": "test",
                    "diagnostics": metrics(model, on_device(encode_rows(rows))) if rows else None}
        return benchmark(args, stockfish, version, epoch, snapshot, identity, loss, held_out)

    if epoch and not cursor and not (benchmarks / f"epoch-{epoch:06}.json").exists():
        if interrupted or not benchmark_pending(*publish(), loss_total / max(1, batches)):
            return
    with training_rows(dataset) as (count, fetch):
        last_epoch = epoch + args.epochs
        while epoch < last_epoch and not interrupted:
            if not cursor:
                batches, loss_total = 0, 0.0
            order = torch.randperm(count, generator=torch.Generator().manual_seed(args.seed + epoch)).tolist()
            print(f"Training epoch {epoch + 1} from row {cursor}/{count}", flush=True)
            while cursor < count and not interrupted:
                indices = order[cursor:cursor + batch]
                rows = on_device(encode_rows(fetch(indices), outcome_weight=0.15))
                optimiser.zero_grad()
                loss = loss_at(model, rows, torch.arange(len(indices), device=device))
                observed = loss.item()
                check(observed == observed and abs(observed) < float("inf"), "Non-finite training loss")
                loss.backward()
                optimiser.step()
                cursor += len(indices)
                batches += 1
                loss_total += observed
                if batches == 1:
                    print(f"First batch complete at row {cursor}/{count}", flush=True)
            completed = cursor == count
            if completed:
                epoch += 1
                cursor = 0
            identity, artefact = publish()
            print(f"Saved checkpoint and latest.kci at epoch {epoch}, row {cursor}", flush=True)
            if completed and not interrupted and not benchmark_pending(identity, artefact, loss_total / batches):
                break


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--python", default="auto")
    parser.add_argument("--models", type=Path, default=Path("models"))
    parser.add_argument("--stockfish", default="./stockfishtmp/stockfishbin")
    parser.add_argument("--pgn", type=Path, action="append", default=[])
    parser.add_argument("--device", choices=("auto", "cpu", "cuda", "xpu", "npu", "mps"), default="auto")
    for key, default in (("epochs", 1), ("seed", 42), ("games", 512), ("endgames", 768), ("labels", 16384),
                         ("depth", 14), ("batch", 0), ("benchmark-ms", 30),
                         ("benchmark-plies", 160), ("benchmark-pairs", 2)):
        parser.add_argument("--" + key, type=int, default=default)
    args = parser.parse_args()
    check(args.epochs > 0 and args.seed >= 0 and args.games > 0 and args.endgames > 0
          and args.labels > 0 and 1 <= args.depth <= 30 and args.batch >= 0 and args.benchmark_ms > 0
          and args.benchmark_plies > 0 and 1 <= args.benchmark_pairs <= len(OPENINGS), "Invalid training limits")
    enter_python(args.python, args.device)
    for signum in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP, signal.SIGQUIT):
        signal.signal(signum, request_stop)
    from model import torch
    args.models.mkdir(parents=True, exist_ok=True)
    for name in ("ckpoints", "benchmarks"):
        (args.models / name).mkdir(exist_ok=True)
    stockfish = which(args.stockfish)
    check(stockfish, f"Stockfish executable not found: {args.stockfish}")
    device = accelerator(torch, args.device)
    threads, batch = capacities(torch, device)
    batch = args.batch or batch
    print(f"Training device {device}, {threads} CPU threads, batch size {batch}", flush=True)
    with (args.models / "training.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        with Teacher(stockfish, expected=None, lines=1, isolate_signals=True) as teacher:
            version = teacher.version
        print(f"Stockfish teacher: {version}", flush=True)
        dataset = prepare_data(args, stockfish, version, threads)
        if dataset is not None:
            run_training(args, stockfish, version, threads, batch, device, dataset)
    return 128 + interrupted if interrupted else 0


if __name__ == "__main__":
    sys.exit(main())
