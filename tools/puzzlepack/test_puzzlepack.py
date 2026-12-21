"""Run: python -m unittest discover -s tools/puzzlepack

Set STOCKFISH to an engine binary to also run the engine tests.
"""
import json
import os
import sys
import tempfile
import unittest
from pathlib import Path

import chess
import zstandard

sys.path.insert(0, str(Path(__file__).parent))
import puzzlepack as pp  # noqa: E402

PACK = Path(__file__).resolve().parents[2] / "res" / "puzzles.jsonl"


class Scoring(unittest.TestCase):
    def test_lichess_formula(self):
        self.assertEqual(pp.winning_chances(cp=0), 50)
        # 50 + 50 * (2 / (1 + exp(-0.368208)) - 1)
        self.assertAlmostEqual(pp.winning_chances(cp=100), 59.1026, places=3)
        self.assertAlmostEqual(pp.winning_chances(cp=100) + pp.winning_chances(cp=-100), 100)
        self.assertEqual(pp.winning_chances(cp=5000), pp.winning_chances(cp=1000))

    def test_mates(self):
        self.assertGreater(pp.winning_chances(mate=1), pp.winning_chances(mate=5))
        self.assertGreater(pp.winning_chances(mate=30), pp.winning_chances(cp=1000))
        self.assertAlmostEqual(pp.winning_chances(mate=3) + pp.winning_chances(mate=-3), 100)
        self.assertRaises(ValueError, pp.winning_chances, mate=0)

    def test_level_boundaries(self):
        cases = {0: 6, 0.1: 5, 3: 5, 3.1: 4, 7: 4, 7.1: 3, 12: 3, 12.1: 2, 20: 2, 20.1: 1, 100: 1}
        for loss, expected in cases.items():
            self.assertEqual(pp.level(loss), expected, loss)

    def test_losses_are_relative_to_the_best_move(self):
        self.assertEqual(pp.losses_from_chances({"a": 40.0, "b": 37.46, "c": 39.98}),
                         {"a": 0, "b": 2.5, "c": 0})


class Selection(unittest.TestCase):
    LOSS = {"a": 0, "b": 2, "c": 9, "d": 50}

    def test_qualifies_needs_spread_and_an_agreeing_solution(self):
        self.assertTrue(pp.qualifies({"loss": self.LOSS, "solution": "a"}))
        self.assertTrue(pp.qualifies({"loss": self.LOSS}))
        self.assertFalse(pp.qualifies({"loss": self.LOSS, "solution": "c"}))
        self.assertFalse(pp.qualifies({"loss": {"a": 0, "b": 50, "c": 60, "d": 70}}))

    def test_selection_does_not_depend_on_grading_order(self):
        ordered = [{"id": str(i)} for i in range(4)]
        graded = {i: {"id": i, "loss": self.LOSS} for i in ("0", "2", "3")}
        self.assertEqual([r["id"] for r in pp.select(ordered, graded, 3)], ["0"])
        graded["1"] = {"id": "1", "loss": self.LOSS}
        self.assertEqual([r["id"] for r in pp.select(ordered, graded, 3)], ["0", "1", "2"])


class Difficulty(unittest.TestCase):
    def test_logistic_fit_recovers_the_direction(self):
        xs = [[1.0, i / 100] for i in range(-200, 200)]
        ys = [float(x[1] + (0.5 if i % 2 else -0.5) > 0) for i, x in enumerate(xs)]
        self.assertGreater(pp.fit_logistic(xs, ys)[1], 1)

    def test_ratings_follow_difficulty_over_the_whole_range(self):
        records = [{"id": str(i), "d": d} for i, d in enumerate((3, 1, 2))]
        rated = pp.assign_ratings(records, lambda r: r["d"])
        self.assertEqual([(r["d"], r["rating"]) for r in rated], [(1, 600), (2, 1600), (3, 2600)])


class Sources(unittest.TestCase):
    ROW = {"PuzzleId": "x", "FEN": "rnbqkbnr/pppp1ppp/8/4p3/8/5P2/PPPPP1PP/RNBQKBNR w KQkq - 0 2",
           "Moves": "g2g4 d8h4", "Rating": "700", "RatingDeviation": "75", "NbPlays": "500",
           "Popularity": "95"}

    def test_opponent_move_is_applied(self):
        candidate = pp.puzzle_candidate(self.ROW)
        board = chess.Board(candidate["fen"])
        self.assertEqual(board.turn, chess.BLACK)
        self.assertEqual(board.piece_at(chess.G4), chess.Piece(chess.PAWN, chess.WHITE))
        self.assertEqual(candidate["solution"], "d8h4")

    def test_unreliable_ratings_are_dropped(self):
        self.assertIsNone(pp.puzzle_candidate({**self.ROW, "RatingDeviation": "200"}))

    def test_truncated_download_yields_only_whole_lines(self):
        text = "".join(f"line {i} {pp.order_key(str(i))}\n" for i in range(20000))
        data = zstandard.ZstdCompressor().compress(text.encode())
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "cut.zst"
            path.write_bytes(data[:len(data) // 2])
            lines = list(pp.complete_lines(path))
        self.assertGreater(len(lines), 100)
        self.assertEqual("".join(lines), text[:sum(map(len, lines))])


@unittest.skipUnless(os.environ.get("STOCKFISH"), "set STOCKFISH to run engine tests")
class Engine(unittest.TestCase):
    def test_grades_every_move_deterministically(self):
        fen = pp.puzzle_candidate(Sources.ROW)["fen"]  # mate in one for Black
        engine = pp.start_engine(os.environ["STOCKFISH"])
        try:
            first = pp.grade_position(engine, fen, 5000)
            second = pp.grade_position(engine, fen, 5000)
        finally:
            engine.quit()
        self.assertEqual(first, second)
        self.assertEqual(set(first), {m.uci() for m in chess.Board(fen).legal_moves})
        self.assertEqual(first["d8h4"], 0)


@unittest.skipUnless(PACK.exists(), "no pack built")
class ShippedPack(unittest.TestCase):
    def test_every_line_matches_the_protocol(self):
        with open(PACK, encoding="utf-8") as handle:
            records = [json.loads(line) for line in handle]
        self.assertGreater(len(records), 200)
        self.assertEqual(len({r["id"] for r in records}), len(records))
        for r in records:
            self.assertEqual(set(r), {"id", "fen", "rating", "loss"})
            board = chess.Board(r["fen"])
            self.assertTrue(board.is_valid(), r["id"])
            self.assertEqual(set(r["loss"]), {m.uci() for m in board.legal_moves}, r["id"])
            self.assertEqual(min(r["loss"].values()), 0, r["id"])
            self.assertTrue(all(0 <= v <= 100 for v in r["loss"].values()), r["id"])
            self.assertGreaterEqual(pp.band_count(r["loss"]), pp.MIN_BANDS, r["id"])
        ratings = [r["rating"] for r in records]
        self.assertLess(min(ratings), 900)
        self.assertGreaterEqual(max(ratings), 2400)


if __name__ == "__main__":
    unittest.main()
