"""Test the versioned PGN process contract against legal replay."""

import json
import subprocess
import sys

KCI = sys.argv[1]
SOURCE = """[Event "Quoted \\"event\\""]
[Result "1-0"]

1.e4 {[%clk 0:01:00] (ignored)} (1.d4 d5 (1...Nf6)) e5 $1
2.Nf3! Nc6 3.Bb5 a6 4.Ba4 Nf6 5.O-O Be7 1-0

[Event "Illegal"]
1.e5 *

[Event "Promotion"]
[SetUp "1"]
[FEN "4k3/P7/8/8/8/8/8/4K3 w - - 0 1"]
1.a8=Q+ *

[Event "En passant"]
[SetUp "1"]
[FEN "4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 2"]
2.exd6 *

[Event "Ambiguous"]
[SetUp "1"]
[FEN "4k3/8/8/8/8/8/8/1N2KN2 w - - 0 1"]
1.Nd2 *

[Event "Disambiguated"]
[SetUp "1"]
[FEN "4k3/8/8/8/8/8/8/1N2KN2 w - - 0 1"]
1.Nbd2 *

[Event "Broken variation"]
1.e4 (1.d4

[Event "Recovered"]
1.d4 d5 *
"""


def parse(pgn):
    raw = subprocess.run(
        [KCI, "import-pgn"], input=pgn, text=True, capture_output=True,
        check=True, timeout=5,
    )
    assert not raw.stderr
    return [json.loads(line) for line in raw.stdout.splitlines()]


games = parse(SOURCE)
assert games[-1] == dict(schema_version=1, type="summary", detected=8, accepted=5, rejected=3), games
assert [game["type"] for game in games[:-1]] == [
    "game", "error", "game", "game", "error", "game", "error", "game",
], games
first = games[0]
assert first["tags"]["Event"] == 'Quoted "event"'
assert first["result"] == "1-0"
assert first["mainline"][0]["clocks"] == ["0:01:00"]
assert first["mainline"][0]["variations"][0][1]["variations"][0][0]["move"] == "g8f6"
assert first["mainline"][1]["nags"] == [1]
assert first["mainline"][2]["nags"] == [1]
assert first["mainline"][8]["move"] == "e1g1"
assert games[2]["mainline"][0]["move"] == "a7a8q"
assert games[3]["mainline"][0]["move"] == "e5d6"
assert games[5]["mainline"][0]["move"] == "b1d2"
for item in games[:-1]:
    if item["type"] == "error":
        assert item["line"] > 0 and item["column"] > 0 and item["reason"]
    else:
        moves = [node["move"] for node in item["mainline"]]
        command = [KCI, "analyse", "--fen", item["initial_fen"], "--nodes", "0"]
        if moves:
            command += ["--moves", *moves]
        subprocess.run(command, capture_output=True, check=True, timeout=5)
assert parse("1.f3 e5 2.g4 Qh4# 0-1")[0]["result"] == "0-1"
assert parse("1.e4# *")[0]["type"] == "error"
assert parse("1.e4 * 1.d4 *")[-1]["accepted"] == 2
assert parse('[Event "Damage"]\n1.e4 {broken\n\n[Event "Next"]\n1.d4 *')[-1]["accepted"] == 1
assert parse("1 . e4 e5 2 Nf3 *")[-1]["accepted"] == 1
assert parse('[Result "1-0"] 1.e4 * 1.d4 *')[-1]["accepted"] == 1
latin1 = subprocess.run([KCI, "import-pgn"], input=b'[Event "Caf\xe9"]\n1.e4 *',
                        capture_output=True, check=True, timeout=5)
assert json.loads(latin1.stdout.splitlines()[0])["tags"]["Event"] == "Café"
quoted_header = parse('1.e4 {Example:\n\n[Event "Inside comment"]\n} e5 *')
assert quoted_header[-1]["accepted"] == 1 and "Inside comment" in quoted_header[0]["mainline"][0]["comments"][0]
print("PASS PGN SAN, structure, damaged-game recovery and legal replay")
