"""PC test of the joystick gestures. Usage: test_joystick.py <folder with joystick.dll>"""
import ctypes
import sys
from pathlib import Path

dll = ctypes.CDLL(str(Path(sys.argv[1]) / "joystick.dll"))
NONE, CENTRE, UP, DOWN, LEFT, RIGHT = range(6)
names = ["", "play", "next", "previous", "forward", "back", "vol+", "vol-"]
now, ok = 0, True


def check(name, steps, want):
    """steps: (direction, ms) pairs; called every 33 ms like on the board"""
    global now, ok
    got = []
    for direction, ms in (*steps, (NONE, 1000)):
        for _ in range(round(ms / 33)):
            now += 33
            a = dll.j_update(direction, now)
            got += [names[a]] if a else []
    ok &= got == want
    print(f"{'PASS' if got == want else 'FAIL'}  {name}: {got}" + ("" if got == want else f", expected {want}"))


check("centre", [(CENTRE, 100)], ["play"])
check("centre held", [(CENTRE, 2000)], ["play"])
check("right once", [(RIGHT, 100)], ["next"])
check("left once", [(LEFT, 100)], ["previous"])
check("right twice", [(RIGHT, 100), (NONE, 130), (RIGHT, 100)], ["forward"])
check("left twice", [(LEFT, 100), (NONE, 130), (LEFT, 100)], ["back"])
check("right twice, slowly", [(RIGHT, 100), (NONE, 600), (RIGHT, 100)], ["next", "next"])
check("right held 1 s", [(RIGHT, 1000)], ["forward"] * 3)
check("left held 1 s", [(LEFT, 1000)], ["back"] * 3)
check("right twice, second held", [(RIGHT, 100), (NONE, 130), (RIGHT, 1000)], ["forward"] * 4)
check("up once", [(UP, 100)], ["vol+"])
check("down held 1 s", [(DOWN, 1000)], ["vol-"] * 6)
check("dragged from the centre to the right", [(CENTRE, 100), (RIGHT, 100)], ["next"])
check("dragged right and back", [(CENTRE, 100), (RIGHT, 100), (CENTRE, 100)], ["next"])
check("dragged right, back, right", [(CENTRE, 66), (RIGHT, 100), (CENTRE, 100), (RIGHT, 100)], ["forward"])
check("right, then up at once", [(RIGHT, 100), (NONE, 66), (UP, 100)], ["next", "vol+"])
check("right, then left at once", [(RIGHT, 100), (NONE, 66), (LEFT, 100)], ["next", "previous"])

want = {(0, 0): CENTRE, (20, 20): CENTRE, (60, 10): RIGHT, (-60, 10): LEFT, (10, -60): UP, (10, 60): DOWN}
got = {p: dll.j_direction(*p, NONE) for p in want}
keep = [dll.j_direction(50, 55, RIGHT), dll.j_direction(50, 55, DOWN), dll.j_direction(0, -28, UP)]
good = got == want and keep == [RIGHT, DOWN, UP]
ok &= good
print(f"{'PASS' if good else 'FAIL'}  directions of the finger")
sys.exit(0 if ok else 1)
