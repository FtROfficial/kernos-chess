# Continuous model training

From the repository root, run `make train` to complete one additional epoch. The target builds KCI and the local corpus generator. It uses `stockfishtmp/stockfishbin` when present, or finds `stockfish` on the path. Set `TRAIN_STOCKFISH=/path/to/stockfish` to choose an executable. The trainer records the teacher's UCI version and binary digest.

On Linux, automatic setup queries `nvidia-smi` and provisions the pinned CUDA PyTorch build when the NVIDIA driver reports a GPU. PyTorch checks device availability before training starts. With a vendor-provisioned environment, set `TRAIN_PYTHON=/path/to/venv/bin/python` to use that environment's CUDA, Intel XPU or supported NPU runtime. Set `TRAIN_DEVICE` to require a particular backend or force CPU. When the automatic probe finds no supported accelerator, training uses the CPU with a thread count derived from `nproc` and a batch size sized using available memory from `free -b`. Linux resource limits and available CUDA memory also cap the automatic settings.

## Data and checkpoints

- `models/data/` holds the source PGNs, generated endgame positions and labelled dataset. When no dataset or PGN exists, the trainer generates seeded legal games. Supply `TRAIN_PGN=/path/to/games.pgn` or put PGNs in `models/data/` to train with played games. The first generation draws from available phases and uses captures, checks and promotions as a tactical sampling signal. Stockfish provides exact MultiPV search scores, and the value target also incorporates the known outcome of completed games where available. The dataset keeps game groups in separate training, validation and test splits.
- `models/ckpoints/latest.pt` holds the weights, optimiser and progress. On a new run, the most recently modified `.pt` in that directory can supply initial weights when `latest.pt` is absent. When interrupted within an epoch, run the same command to continue at the saved row using its original dataset and seed. Ctrl+C, SIGTERM, SIGHUP and SIGQUIT request a stop at a batch boundary. An interrupted corpus build reuses teacher labels already saved under `models/data/`.
- `models/latest.kci` is the native model. It and `models/latest.json` are published after each epoch and when training pauses within an epoch. The native model can be opened by KCI using `--model models/latest.kci` or the UCI `EvalFile` option.
- `models/benchmarks/` holds the native snapshot and report for each completed epoch, together with its match suite. An unfinished match benchmark is rerun before the next epoch begins. Keep this directory and the checkpoint together when moving a run.

`make clean` can remove the build outputs and Python environment. The next `make train` can recreate them from the repository and persistent files. Use a separate `TRAIN_MODELS` directory to start with a different corpus or to run a smoke test without writing into the main training run.

## Make settings

| Setting | Default | Purpose |
| --- | --- | --- |
| `TRAIN_MODELS` | `models` | Directory for all persistent training state |
| `TRAIN_EPOCHS` | `1` | Additional epochs to complete in this invocation |
| `TRAIN_PYTHON` | `auto` | Managed PyTorch environment or path to a provisioned interpreter |
| `TRAIN_DEVICE` | `auto` | Device selection, also accepts `cpu`, `cuda`, `xpu`, `npu` or `mps` |
| `TRAIN_PGN` | | Local PGN source for a new corpus |
| `TRAIN_GAMES` | `512` | Seeded games when PGN data is missing |
| `TRAIN_ENDGAMES` | `768` | Generated endgame positions |
| `TRAIN_LABELS` | `16384` | Upper limit on positions selected for labelling |
| `TRAIN_DEPTH` | `14` | Stockfish labelling search depth |
| `TRAIN_BATCH` | `0` | Batch size, with zero selecting it automatically |
| `TRAIN_BENCHMARK_MS` | `30` | Wall-time search budget per engine move |
| `TRAIN_BENCHMARK_PLIES` | `160` | Plies allowed after each opening |
| `TRAIN_BENCHMARK_PAIRS` | `2` | Opening pairs per mode, from one to four |

## Reading the benchmark

The match report stores moves and results for conventional evaluation, learned value only, learned policy only and both heads. Kernos plays each opening with both colours against the same Stockfish binary. Compare epochs using the same suite and host. The report lists games that reach the ply cap separately from chess draws. It also retains diagnostics from up to 128 positions in the frozen test split. Agreement with teacher scores and policy rankings can help diagnose training progress. Assess playing strength from completed games across repeated matched trials.
