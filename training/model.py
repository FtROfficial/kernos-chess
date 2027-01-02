"""Train and export the Stage H CPU value and move-ordering model."""

import argparse
from dataclasses import dataclass
import fcntl
import io
import json
from pathlib import Path
import random
from statistics import mean
import struct
import sys
import warnings
import zlib

# Tensor construction here uses Python data and Torch operations.
warnings.filterwarnings("ignore", message="Failed to initialize NumPy")
import torch
from torch import nn
from torch.nn import functional as F

from dataset import SPLITS, atomic_write, binary_digest, check, digest, encode, validate


FEATURES = 781
HIDDEN = 64
ACTIONS = 133
RESIDUAL_CP = 1000
MAGIC = b"KCIHM001"
PIECES = "pnbrqk"
VALUES = (100, 320, 330, 500, 900, 0)


def square(text):
    return (int(text[1]) - 1) * 8 + ord(text[0]) - ord("a")


def decode_fen(fen):
    placement, side, castles, target, clock, _ = fen.split()
    board = {}
    for rank, row in enumerate(reversed(placement.split("/"))):
        column = 0
        for character in row:
            if character.isdigit():
                column += int(character)
            else:
                board[rank * 8 + column] = character
                column += 1
    return board, side, castles, target, int(clock)


def features_and_baseline(fen, legal):
    board, side, castles, target, clock = decode_fen(fen)
    features = [0.0] * FEATURES
    baseline = 0
    for index, piece in board.items():
        kind = PIECES.index(piece.lower())
        white = piece.isupper()
        own = white == (side == "w")
        plane = kind if own else kind + 6
        features[plane * 64 + (index if side == "w" else index ^ 56)] = 1.0
        file, rank = index % 8, index // 8
        bonus = 0
        if kind == 0:
            bonus = 5 * (rank - 1 if white else 6 - rank)
        elif kind in (1, 2):
            bonus = 5 * min(file, rank, 7 - file, 7 - rank)
        baseline += (VALUES[kind] + bonus) * (1 if own else -1)
    for index, flag in enumerate("KQkq" if side == "w" else "kqKQ"):
        features[768 + index] = float(flag in castles)
    if target != "-" and any(
        move[2:4] == target and move[0] != target[0] and
        board.get(square(move[:2]), "").lower() == "p" for move in legal
    ):
        features[772 + square(target) % 8] = 1.0
    features[780] = min(clock, 100) / 100
    return features, baseline


def action(move, side):
    start, end = square(move[:2]), square(move[2:4])
    if side == "b":
        start, end = start ^ 56, end ^ 56
    promotion = " nbrq".index(move[4] if len(move) == 5 else " ")
    return start, 64 + end, 128 + promotion


class Model(nn.Module):
    def __init__(self):
        super().__init__()
        self.trunk = nn.Linear(FEATURES, HIDDEN)
        self.value = nn.Linear(HIDDEN, 1)
        self.policy = nn.Linear(HIDDEN, ACTIONS)

    def forward(self, features):
        hidden = self.trunk(features).relu()
        return self.value(hidden).squeeze(-1), self.policy(hidden)


@dataclass
class Rows:
    features: torch.Tensor
    actions: torch.Tensor
    mask: torch.Tensor
    target_policy: torch.Tensor
    target_value: torch.Tensor
    value_mask: torch.Tensor
    children: list


def read_rows(directory, split):
    children = [json.loads(line) for line in (directory / (split + ".jsonl")).read_bytes().splitlines()]
    check(children, f"Dataset split is empty: {split}")
    return encode_rows(children)


def encode_rows(children, outcome_weight=0):
    inputs, actions, masks, policy, values, value_masks = [], [], [], [], [], []
    for item in children:
        row_features, baseline = features_and_baseline(item["fen"], item["legal_moves"])
        inputs.append(row_features)
        alternatives = item["candidates"]
        prior = [action(candidate["move"], item["side_to_move"]) for candidate in alternatives]
        padding = 3 - len(prior)
        actions.append(prior + [(0, 0, 0)] * padding)
        masks.append([True] * len(prior) + [False] * padding)

        scores = [candidate["score"] for candidate in alternatives]
        is_cp = scores[0]["kind"] == "centipawns"
        raw_value = (scores[0]["value"] - baseline) / RESIDUAL_CP if is_cp else 0
        outcome = item.get("game_outcome")
        if outcome_weight and is_cp and outcome in ("1-0", "0-1", "1/2-1/2"):
            result_cp = 0
            if outcome != "1/2-1/2":
                result_cp = 600 if (outcome == "1-0") == (item["side_to_move"] == "w") else -600
            raw_value = (1 - outcome_weight) * raw_value + outcome_weight * (result_cp - baseline) / RESIDUAL_CP
        values.append(max(-1.0, min(1.0, raw_value)))
        value_masks.append(is_cp)
        if all(score["kind"] == "centipawns" for score in scores):
            # Retain relative confidence between alternatives.
            targets = [max(-15.0, min(15.0, score["value"] / 100)) for score in scores]
        else:
            targets = [-float(rank) for rank in range(len(prior))]
        probabilities = torch.tensor(targets).softmax(0).tolist()
        policy.append(probabilities + [0.0] * padding)
        item["conventional_cp"] = baseline
    return Rows(torch.tensor(inputs), torch.tensor(actions), torch.tensor(masks),
                torch.tensor(policy), torch.tensor(values), torch.tensor(value_masks), children)


def selected_logits(policy, actions):
    return policy.gather(1, actions.flatten(1)).reshape(actions.shape).sum(-1)


def loss_at(model, batch, indices):
    value, policy = model(batch.features[indices])
    value_active = batch.value_mask[indices]
    errors = F.smooth_l1_loss(value, batch.target_value[indices], beta=0.1, reduction="none")
    value_loss = (errors * value_active).sum() / value_active.sum().clamp_min(1)

    mask = batch.mask[indices]
    values = selected_logits(policy, batch.actions[indices]).masked_fill(~mask, -1e9)
    policy_active = mask.sum(-1) > 1
    cross_entropy = -(values.log_softmax(-1) * batch.target_policy[indices]).sum(-1)
    policy_loss = (cross_entropy * policy_active).sum() / policy_active.sum().clamp_min(1)
    return value_loss + 0.25 * policy_loss


@torch.no_grad()
def metrics(model, batch):
    indices = torch.arange(len(batch.children), device=batch.features.device)
    loss = loss_at(model, batch, indices).item()
    value, policy = model(batch.features)
    ranked = selected_logits(policy, batch.actions).masked_fill(~batch.mask, -1e9).argmax(-1)
    results = {}
    for group in ("all", "opening", "middlegame", "endgame"):
        children = [index for index, row in enumerate(batch.children)
                    if group == "all" or row["game_phase"] == group]
        better, baseline, hit = [], [], []
        for index in children:
            row = batch.children[index]
            label = row["candidates"][0]["score"]
            conventional = row["conventional_cp"]
            if label["kind"] == "centipawns":
                predicted = conventional + value[index].clamp(-1, 1).item() * RESIDUAL_CP
                better.append(abs(label["value"] - predicted))
                baseline.append(abs(label["value"] - conventional))
            if len(row["candidates"]) > 1:
                hit.append(int(ranked[index] == 0))
        results[group] = {"records": len(children), "centipawn_records": len(baseline),
                          "hybrid_mae_cp": mean(better) if better else None,
                          "conventional_mae_cp": mean(baseline) if baseline else None,
                          "ranked_records": len(hit), "policy_top1": mean(hit) if hit else None}
    return {"loss": loss, "groups": results}


def environment(seed):
    torch.set_num_threads(1)
    torch.set_num_interop_threads(1)
    torch.use_deterministic_algorithms(True)
    random.seed(seed)
    torch.manual_seed(seed)


def save_checkpoint(path, payload):
    buffer = io.BytesIO()
    torch.save(payload, buffer)
    atomic_write(path, buffer.getvalue())


def train(args):
    manifest = validate(args.dataset)
    check(args.epochs >= 1 and args.batch >= 1 and args.seed >= 0
          and args.stop_after >= 0, "Invalid training limits")
    args.run.mkdir(parents=True, exist_ok=True)
    with (args.run / "training.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        train_locked(args, manifest)


def train_locked(args, manifest):
    environment(args.seed)
    model = Model()
    optimiser = torch.optim.AdamW(model.parameters(), lr=1e-3, weight_decay=1e-4)
    settings = {"dataset_hash": digest(encode(manifest)), "trainer_sha256": binary_digest(__file__),
                "torch": str(torch.__version__), "python": sys.version.split()[0],
                "seed": args.seed, "batch": args.batch, "epochs": args.epochs,
                "device": "cpu", "features": FEATURES, "hidden": HIDDEN, "actions": ACTIONS}
    checkpoint = args.run / "checkpoint.pt"
    previous = []
    best = None
    best_loss = float("inf")
    best_epoch = 0
    if checkpoint.exists():
        saved = torch.load(checkpoint, map_location="cpu", weights_only=True)
        # This refactor keeps the legacy training objective and
        # output byte format. Accept that exact prior trainer.
        compatible = dict(saved["settings"])
        if compatible["trainer_sha256"] == "49d4241f0b43ed62d31159ae893b3aa8aa58f838be0f978eb7886056a93ec811":
            compatible["trainer_sha256"] = settings["trainer_sha256"]
        check(compatible == settings, "Training checkpoint configuration differs")
        model.load_state_dict(saved["weights"])
        optimiser.load_state_dict(saved["optimiser"])
        torch.set_rng_state(saved["torch_rng"])
        random.setstate(saved["python_rng"])
        previous, best, best_loss, best_epoch = (
            saved["metrics"], saved["best"], saved["best_loss"], saved["best_epoch"])
    train_rows = read_rows(args.dataset, "train")
    val_rows = read_rows(args.dataset, "validation")
    limit = min(args.epochs, len(previous) + args.stop_after) if args.stop_after else args.epochs
    for epoch in range(len(previous) + 1, limit + 1):
        for indices in torch.randperm(len(train_rows.children)).split(args.batch):
            optimiser.zero_grad()
            loss = loss_at(model, train_rows, indices)
            loss.backward()
            optimiser.step()
        validation = metrics(model, val_rows)
        check(torch.isfinite(torch.tensor(validation["loss"])).item(), "Non-finite validation loss")
        if validation["loss"] < best_loss:
            best = {name: value.detach().clone() for name, value in model.state_dict().items()}
            best_loss = validation["loss"]
            best_epoch = epoch
        report = {"epoch": epoch, "train": metrics(model, train_rows), "validation": validation}
        previous.append(report)
        save_checkpoint(checkpoint, {"settings": settings, "epoch": epoch,
                      "weights": model.state_dict(), "optimiser": optimiser.state_dict(),
                      "torch_rng": torch.get_rng_state(), "python_rng": random.getstate(),
                      "metrics": previous, "best": best, "best_loss": best_loss,
                      "best_epoch": best_epoch})
        atomic_write(args.run / "epochs.jsonl", b"".join(map(encode, previous)))
        print(json.dumps(report, sort_keys=True), flush=True)
    print(f"Checkpointed epoch {len(previous)} of {args.epochs}; selected epoch {best_epoch}")


def native_export(model):
    states = model.state_dict()
    tensors = [states["trunk.weight"].transpose(0, 1), states["trunk.bias"],
               states["value.weight"], states["value.bias"],
               states["policy.weight"], states["policy.bias"]]
    values = [value for tensor in tensors for value in tensor.flatten().tolist()]
    payload = struct.pack(f"<{len(values)}f", *values)
    identity = digest(payload)
    contents = identity.encode() + payload
    artefact = MAGIC + struct.pack("<I", zlib.crc32(contents)) + contents
    return identity, artefact


def export(args):
    manifest = validate(args.dataset)
    saved = torch.load(args.run / "checkpoint.pt", map_location="cpu", weights_only=True)
    check(saved["settings"]["dataset_hash"] == digest(encode(manifest)), "Export dataset differs")
    check(saved["epoch"] == saved["settings"]["epochs"], "Complete training before publishing")
    environment(saved["settings"]["seed"])
    model = Model()
    model.load_state_dict(saved["best"])
    identity, artefact = native_export(model)
    args.output.mkdir(parents=True, exist_ok=True)
    binary = args.output / "model.kci"
    report = args.output / "manifest.json"
    if binary.exists():
        check(binary.read_bytes() == artefact, "Model export exists with different contents")
    if not binary.exists():
        atomic_write(binary, artefact)
    published = {"model_version": identity, "format": "KCIHM001", "weights_sha256": digest(artefact),
                 "dataset": manifest["dataset_version"], "training": saved["settings"],
                 "checkpoint_sha256": binary_digest(args.run / "checkpoint.pt"),
                 "selected_epoch": saved["best_epoch"],
                 "validation": saved["metrics"][saved["best_epoch"] - 1]["validation"],
                 "test": metrics(model, read_rows(args.dataset, "test"))}
    if report.exists():
        check(json.loads(report.read_bytes()) == published, "Model manifest exists with different contents")
    else:
        atomic_write(report, encode(published))
    print(f"Published model {identity} from epoch {saved['best_epoch']}")
    print(json.dumps(published["test"], sort_keys=True))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="mode", required=True)
    for name in ("train", "export"):
        sub = modes.add_parser(name)
        sub.add_argument("--dataset", type=Path, required=True)
        sub.add_argument("--run", type=Path, required=True)
        if name == "train":
            sub.add_argument("--seed", type=int, default=42)
            sub.add_argument("--epochs", type=int, default=12)
            sub.add_argument("--batch", type=int, default=64)
            sub.add_argument("--stop-after", type=int, default=0)
        else:
            sub.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    (train if args.mode == "train" else export)(args)


if __name__ == "__main__":
    main()
