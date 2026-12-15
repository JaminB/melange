"""Offline builder for res/puzzles.jsonl (docs/phone-protocol.md sections 6 and 7).

    python -I puzzlepack.py sample        --work DIR                  # positions from Lichess games
    python -I puzzlepack.py grade         --work DIR --engine SF.exe  # grade every legal move
    python -I puzzlepack.py puzzle-yield  --work DIR --engine SF.exe  # how often puzzles qualify
    python -I puzzlepack.py build         --work DIR --out ../../res/puzzles.jsonl

DIR is a scratch directory outside the repository: it keeps the downloaded prefixes and the grades,
so every step can be rerun or resumed. Sources are CC0 (database.lichess.org). Stockfish is only run
here, offline; neither it nor python-chess is shipped.

Positions come from ordinary games because puzzles are only-move positions: every move but the
solution loses a lot, so an answer could only ever be graded God or CPU1.

`rating` is an estimate of difficulty, not a measured rating: see difficulty_model().
"""
import argparse
import csv
import hashlib
import io
import json
import math
import random
import statistics
import sys
import time
import urllib.request
from collections import Counter
from multiprocessing import Pool
from pathlib import Path

import chess
import chess.engine
import chess.pgn
import zstandard

PUZZLE_URL = "https://database.lichess.org/lichess_db_puzzle.csv.zst"
GAMES_URL = "https://database.lichess.org/standard/lichess_db_standard_rated_2026-11.pgn.zst"
SEED = "melange-1"
NODES = 150_000
HASH_MB = 16
MAX_JOBS = 4
PACK_SIZE = 500
MIN_BANDS = 4                    # distinct level bands a position needs among its legal moves
MAX_SOLUTION_LOSS = 3            # puzzle-yield: this engine agrees with the solution
SHALLOW_DEPTHS = (1, 4, 8)       # search depths probed for how obvious a good move is
RATING_RANGE = (600, 2600)       # easiest .. hardest position in the pack


# --- Scoring -------------------------------------------------------------------------------------

def winning_chances(cp=None, mate=None):
    """0..100 for the side the score belongs to.

    Lichess's formula (lila ui/lib/src/ceval/winningChances.ts, scalachess eval.scala):
    2 / (1 + exp(-0.00368208 * cp)) - 1, cp clamped to +-1000. Mate in n counts as
    (21 - min(10, n)) * 100 centipawns, unclamped, as lila's client does, so that missing a quick
    mate costs something even when the move played is still crushing.
    mate > 0: this side mates; mate < 0: this side is mated.
    """
    if mate is not None:
        if mate == 0:
            raise ValueError("mate 0 has no sign")
        cp = (21 - min(10, abs(mate))) * 100 * (1 if mate > 0 else -1)
    else:
        cp = max(-1000, min(1000, cp))
    return 100 / (1 + math.exp(-0.00368208 * cp))


def level(loss):
    """Level 1..6 for the winning-chance points given up (protocol section 6)."""
    for bound, result in ((0, 6), (3, 5), (7, 4), (12, 3), (20, 2)):
        if loss <= bound:
            return result
    return 1


def losses_from_chances(chances):
    """{uci: chances} -> {uci: points given up against the best move}, one decimal."""
    best = max(chances.values())
    result = {}
    for move, value in chances.items():
        loss = round(best - value, 1)
        result[move] = int(loss) if loss == int(loss) else loss
    return result


def band_count(loss):
    return len({level(v) for v in loss.values()})


def qualifies(record):
    solution = record.get("solution")
    if solution is not None and record["loss"][solution] > MAX_SOLUTION_LOSS:
        return False
    return band_count(record["loss"]) >= MIN_BANDS


def order_key(identifier):
    return hashlib.sha256(f"{SEED}:{identifier}".encode()).hexdigest()


def select(ordered, graded, size):
    """The first `size` qualifying candidates in candidate order.

    It stops at the first ungraded candidate, so the choice does not depend on which worker
    finished first or on how far an interrupted run got.
    """
    chosen = []
    for candidate in ordered:
        record = graded.get(candidate["id"])
        if record is None or len(chosen) >= size:
            break
        if qualifies(record):
            chosen.append(record)
    return chosen


# --- Difficulty ----------------------------------------------------------------------------------

def features(record):
    """What makes a position hard, from the position and its grades only."""
    board = chess.Board(record["fen"])
    loss = record["loss"]
    best = chess.Move.from_uci(min(loss, key=lambda m: (loss[m], m)))
    return [
        1.0,
        sum(v <= 3 for v in loss.values()) / len(loss),    # share of good moves
        math.log(len(loss)),
        statistics.median(loss.values()) / 100,            # cost of a careless move
        float(board.is_capture(best)),
        float(board.gives_check(best)),
        math.log2(record["shallow"]),                      # how deep a search needs to look
    ]


def solve(matrix, vector):
    rows = [row[:] + [value] for row, value in zip(matrix, vector)]
    n = len(rows)
    for column in range(n):
        pivot = max(range(column, n), key=lambda r: abs(rows[r][column]))
        rows[column], rows[pivot] = rows[pivot], rows[column]
        for r in range(n):
            if r != column:
                factor = rows[r][column] / rows[column][column]
                rows[r] = [a - factor * b for a, b in zip(rows[r], rows[column])]
    return [rows[i][n] / rows[i][i] for i in range(n)]


def logistic(x, weights):
    return 1 / (1 + math.exp(-sum(a * b for a, b in zip(x, weights))))


def fit_logistic(xs, ys, ridge=1.0, steps=30):
    """Ridge logistic regression by Newton's method. xs[i][0] is the unpenalised intercept."""
    weights = [0.0] * len(xs[0])
    for _ in range(steps):
        gradient = [0 if i == 0 else -ridge * w for i, w in enumerate(weights)]
        hessian = [[ridge if i == j and i else 1e-9 if i == j else 0.0
                    for j in range(len(weights))] for i in range(len(weights))]
        for x, y in zip(xs, ys):
            p = logistic(x, weights)
            for i, a in enumerate(x):
                gradient[i] += (y - p) * a
                for j, b in enumerate(x):
                    hessian[i][j] += p * (1 - p) * a * b
        weights = [w + d for w, d in zip(weights, solve(hessian, gradient))]
    return weights


def observations(records):
    """One per graded game position: did the human, of this rating, play a good move?"""
    xs = [features(r) + [(r["elo"] - 1500) / 400] for r in records]
    ys = [float(r["loss"][r["played"]] <= 3) for r in records]
    return xs, ys


def difficulty_model(records):
    """Fitted on what players of known rating did in these very positions.

    Returns a function: record -> difficulty, higher is harder (minus the log-odds that a 1500
    player finds a good move). The data are far too weak to say at which rating a position is
    solved, so build() only uses the order and spreads it over RATING_RANGE.
    """
    weights = fit_logistic(*observations(records))
    return weights, lambda r: -sum(a * b for a, b in zip(features(r), weights))


def assign_ratings(records, difficulty):
    low, high = RATING_RANGE
    ordered = sorted(records, key=lambda r: (difficulty(r), r["id"]))
    step = (high - low) / max(1, len(ordered) - 1)
    return [{**r, "rating": round(low + i * step)} for i, r in enumerate(ordered)]


def log_loss(ys, ps):
    return -sum(math.log(p if y else 1 - p) for y, p in zip(ys, ps)) / len(ys)


def cross_validate(xs, ys, folds=5):
    predicted, baseline = [None] * len(ys), [None] * len(ys)
    for fold in range(folds):
        train = [i for i in range(len(ys)) if i % folds != fold]
        weights = fit_logistic([xs[i] for i in train], [ys[i] for i in train])
        mean = sum(ys[i] for i in train) / len(train)
        for i in range(fold, len(ys), folds):
            predicted[i], baseline[i] = logistic(xs[i], weights), mean
    return log_loss(ys, predicted), log_loss(ys, baseline)


def spearman(a, b):
    def ranks(values):
        order = sorted(range(len(values)), key=values.__getitem__)
        result = [0] * len(values)
        for rank, i in enumerate(order):
            result[i] = rank
        return result
    return statistics.correlation(ranks(a), ranks(b))


# --- Sources -------------------------------------------------------------------------------------

def fetch_prefix(url, size, path):
    """The first `size` bytes of `url`, cached so that reruns see the same data."""
    if not path.exists():
        request = urllib.request.Request(url, headers={"Range": f"bytes=0-{size - 1}",
                                                       "User-Agent": "puzzlepack"})
        with urllib.request.urlopen(request) as response:
            if response.status != 206:
                raise RuntimeError(f"{url}: no range support (HTTP {response.status})")
            data = response.read()
            meta = {"url": url, "bytes": len(data), "etag": response.headers.get("ETag"),
                    "sha256": hashlib.sha256(data).hexdigest()}
        path.write_bytes(data)
        path.with_suffix(".meta.json").write_text(json.dumps(meta, indent=1))
    return path


def complete_lines(path):
    """Lines of a truncated .zst file; the cut last line is dropped."""
    with open(path, "rb") as raw:
        reader = zstandard.ZstdDecompressor().stream_reader(raw, read_across_frames=True)
        text = io.TextIOWrapper(reader, encoding="utf-8", newline="")
        try:
            for line in text:
                if line.endswith("\n"):
                    yield line
        except zstandard.ZstdError:
            return


def puzzle_candidate(row):
    """A candidate from a puzzle CSV row, or None.

    The CSV's FEN is before the opponent's move: the puzzle is the position after Moves[0],
    and Moves[1] is the first solution move.
    """
    if (int(row["RatingDeviation"]) > 90 or int(row["NbPlays"]) < 100
            or int(row["Popularity"]) < 80):
        return None
    moves = row["Moves"].split()
    board = chess.Board(row["FEN"])
    board.push_uci(moves[0])
    solution = chess.Move.from_uci(moves[1])
    if solution not in board.legal_moves:
        raise ValueError(f"{row['PuzzleId']}: illegal solution")
    return {"id": row["PuzzleId"], "fen": board.fen(), "rating": int(row["Rating"]),
            "solution": moves[1]}


def game_candidates(path, count):
    """One position per rated blitz-or-slower game, at a seeded ply between 10 and 60.

    Keeps the move played and the mover's rating, the data the difficulty estimate is fitted on.
    """
    stream = io.StringIO("".join(complete_lines(path)))
    found, seen = [], set()
    while len(found) < count:
        game = chess.pgn.read_game(stream)
        if game is None:
            break
        headers = game.headers
        base = headers.get("TimeControl", "0").split("+")[0]
        if not base.isdigit() or int(base) < 180:
            continue
        identifier = headers.get("Site", "").rsplit("/", 1)[-1]
        moves = list(game.mainline_moves())
        ply = random.Random(f"{SEED}:{identifier}").randint(10, 60)
        if len(moves) <= ply:
            continue
        board = game.board()
        for move in moves[:ply]:
            board.push(move)
        elo = headers.get("WhiteElo" if board.turn else "BlackElo", "?")
        if board.legal_moves.count() < MIN_BANDS or board.epd() in seen or not elo.isdigit():
            continue
        seen.add(board.epd())
        found.append({"id": f"g{identifier}-{ply}", "fen": board.fen(), "elo": int(elo),
                      "played": moves[ply].uci()})
    return found


# --- Grading -------------------------------------------------------------------------------------

_engine = None
_nodes = NODES


def start_engine(path):
    engine = chess.engine.SimpleEngine.popen_uci(path)
    engine.configure({"Threads": 1, "Hash": HASH_MB})
    return engine


def grade_position(engine, fen, nodes):
    """Loss for every legal move: one fixed-node search per move, each from an empty hash."""
    board = chess.Board(fen)
    chances = {}
    for move in sorted(board.legal_moves, key=chess.Move.uci):
        # A new `game` object makes python-chess send ucinewgame, which clears the hash.
        info = engine.analyse(board, chess.engine.Limit(nodes=nodes), root_moves=[move],
                              game=object())
        score = info["score"].pov(board.turn)
        mate = score.mate()
        chances[move.uci()] = winning_chances(cp=None if mate is not None else score.score(),
                                              mate=mate)
    return losses_from_chances(chances)


def shallow_depth(engine, fen, loss):
    """The first probed depth whose best move is good, else the next power of two above."""
    board = chess.Board(fen)
    for depth in SHALLOW_DEPTHS:
        info = engine.analyse(board, chess.engine.Limit(depth=depth), game=object())
        if loss[info["pv"][0].uci()] <= 3:
            return depth
    return 2 * SHALLOW_DEPTHS[-1]


def _init_worker(path, nodes):
    global _engine, _nodes
    _engine, _nodes = start_engine(path), nodes


def _grade(candidate):
    started = time.time()
    loss = grade_position(_engine, candidate["fen"], _nodes)
    shallow = shallow_depth(_engine, candidate["fen"], loss)
    return {**candidate, "loss": loss, "shallow": shallow, "nodes": _nodes, "seconds": round(time.time() - started, 2)}


def read_jsonl(path):
    if not path.exists():
        return []
    with open(path, encoding="utf-8") as handle:
        return [json.loads(line) for line in handle if line.endswith("\n")]


def grade_all(todo, out, engine, jobs, nodes, wanted=lambda candidate: True, done=lambda r: None):
    """Grade candidates in order, appending to `out`; `wanted` is asked as each one is queued."""
    pending = []
    iterator = iter(todo)
    with Pool(jobs, _init_worker, (engine, nodes)) as pool, open(out, "a", encoding="utf-8") as log:
        while True:
            while len(pending) < jobs * 2:
                candidate = next((c for c in iterator if wanted(c)), None)
                if candidate is None:
                    break
                pending.append(pool.apply_async(_grade, (candidate,)))
            if not pending:
                return
            record = pending.pop(0).get()
            log.write(json.dumps(record, separators=(",", ":")) + "\n")
            log.flush()
            done(record)


# --- Commands ------------------------------------------------------------------------------------

def write_jsonl(path, records):
    with open(path, "w", encoding="utf-8", newline="\n") as handle:
        handle.writelines(json.dumps(r, separators=(",", ":")) + "\n" for r in records)


def sample(args):
    path = fetch_prefix(GAMES_URL, args.megabytes << 20, args.work / "games.pgn.zst")
    candidates = sorted(game_candidates(path, args.count), key=lambda c: order_key(c["id"]))
    write_jsonl(args.work / "candidates.jsonl", candidates)
    print(f"{len(candidates)} game positions")


def run_grading(args, todo, out, wanted=lambda c: True, done=lambda r: None):
    graded = {r["id"]: r for r in read_jsonl(out)}
    if any(r["nodes"] != args.nodes for r in graded.values()):
        sys.exit(f"{out} was graded with another node count; use a new --work directory")
    count = sum(map(qualifies, graded.values()))
    started = time.time()

    def finished(record):
        nonlocal count
        graded[record["id"]] = record
        count += qualifies(record)
        done(record)
        if len(graded) % 50 == 0:
            print(f"{len(graded)} graded, {count} qualify, {time.time() - started:.0f} s", flush=True)

    grade_all((c for c in todo if c["id"] not in graded), out, args.engine, args.jobs, args.nodes,
              lambda c: wanted(count), finished)
    print(f"done: {len(graded)} graded, {count} qualify, {time.time() - started:.0f} s this run")
    return list(graded.values())


def grade(args):
    run_grading(args, read_jsonl(args.work / "candidates.jsonl"), args.work / "graded.jsonl",
                wanted=lambda count: count < args.size)


def puzzle_yield(args):
    path = fetch_prefix(PUZZLE_URL, args.megabytes << 20, args.work / "puzzles.csv.zst")
    lines = complete_lines(path)
    rows = csv.DictReader(lines, fieldnames=next(csv.reader([next(lines)])))
    candidates = [c for c in map(puzzle_candidate, rows) if c]
    candidates.sort(key=lambda c: order_key(c["id"]))
    records = run_grading(args, candidates[:args.count], args.work / "puzzles-graded.jsonl")
    report(records)


def report(records):
    qualifying = sum(map(qualifies, records))
    print(f"graded {len(records)}, qualifying {qualifying} "
          f"({100 * qualifying / max(1, len(records)):.1f}%)")
    print("distinct level bands per graded position:",
          sorted(Counter(band_count(r["loss"]) for r in records).items()))
    print(f"engine time {sum(r['seconds'] for r in records):.0f} process-seconds")


def build(args):
    ordered = read_jsonl(args.work / "candidates.jsonl")
    graded = {r["id"]: r for r in read_jsonl(args.work / "graded.jsonl")}
    chosen = select(ordered, graded, args.size)
    if not graded or not chosen:
        raise SystemExit(f"nothing to pack: {len(graded)} graded, {len(chosen)} qualify (run sample and grade first)")
    # Fit on every graded position, not only the qualifying ones.
    records = list(graded.values())
    weights, difficulty = difficulty_model(records)
    packed = assign_ratings(chosen, difficulty)
    write_jsonl(args.out, ({k: r[k] for k in ("id", "fen", "rating", "loss")} for r in packed))

    report(records)
    moves = Counter(level(v) for r in packed for v in r["loss"].values())
    print("packed moves by level:", {k: f"{100 * moves[k] / sum(moves.values()):.1f}%"
                                     for k in range(1, 7)})
    print("mean share of moves per position by level:", {k: f"{100 * statistics.mean(
        sum(level(v) == k for v in r['loss'].values()) / len(r['loss']) for r in packed):.1f}%"
        for k in range(1, 7)})
    names = ("intercept", "good share", "log moves", "median loss", "capture", "check",
             "log depth", "elo")
    print("difficulty fit:", {n: round(w, 2) for n, w in zip(names, weights)})
    model, baseline = cross_validate(*observations(records))
    print(f"5-fold log loss {model:.3f}, constant guess {baseline:.3f}")
    puzzles = [r for r in read_jsonl(args.work / "puzzles-graded.jsonl")]
    if len(puzzles) > 2:
        rho = spearman([difficulty(r) for r in puzzles], [r["rating"] for r in puzzles])
        print(f"check against {len(puzzles)} puzzle ratings: Spearman {rho:.2f}")
    print("good-move rate by rating quarter:", [round(statistics.mean(
        r["loss"][r["played"]] <= 3 for r in packed[i * len(packed) // 4:(i + 1) * len(packed) // 4]),
        2) for i in range(4)])
    print(f"{len(packed)} positions, {args.out.stat().st_size} bytes -> {args.out}")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    for name, function in (("sample", sample), ("grade", grade), ("puzzle-yield", puzzle_yield),
                           ("build", build)):
        command = commands.add_parser(name)
        command.set_defaults(run=function)
        command.add_argument("--work", type=Path, required=True)
        if function in (grade, puzzle_yield):
            command.add_argument("--engine", required=True, help="path to Stockfish")
            command.add_argument("--jobs", type=int, default=MAX_JOBS,
                                 choices=range(1, MAX_JOBS + 1))
            command.add_argument("--nodes", type=int, default=NODES)
        if function in (grade, build):
            command.add_argument("--size", type=int, default=PACK_SIZE)
        if function in (sample, puzzle_yield):
            command.add_argument("--megabytes", type=int, default=3 if function is sample else 8)
            command.add_argument("--count", type=int, default=2000 if function is sample else 200)
        if function is build:
            command.add_argument("--out", type=Path, required=True)
    args = parser.parse_args(argv)
    args.work.mkdir(parents=True, exist_ok=True)
    args.run(args)


if __name__ == "__main__":
    main()
