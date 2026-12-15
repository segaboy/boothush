# SPDX-License-Identifier: GPL-2.0-only
"""Relay power station. Two parallel galleries meet at the switch deck."""
from tideworks_faces import build_world

RELAY = (
    "1111112222222222",
    "1...112...22...2",
    "1.1..12.2....2.2",
    "1.....4........2",
    "11...12........2",
    "1..1.122..222..2",
    "1....12...222..2",
    "1.11.12........2",
    "1....122.......2",
    "1111.1333.....33",
    "11...1333.....33",
    "1..111333.....33",
    "1..1.13..3...3.3",
    "11...13........3",
    "1111113....5...3",
    "3333333333333333",
)
SITES = (
    ("info_player_start", 2, 3),
    ("tide_key", 4, 3),
    ("tide_skimmer", 11, 3),
    ("tide_exit", 11, 14),
    ("tide_door", 6, 3),
    ("tide_medkit", 7, 6),
)


def elevation(x, y):
    if x < 6 or y < 9:
        return 0
    return (32, 64, 160, 128)[min(3, y-9)]


def relay_bsp():
    if len(RELAY) != 16 or any(len(row) != 16 for row in RELAY):
        raise ValueError("expected a 16 by 16 relay level")
    return build_world(RELAY, SITES, elevation, "Relay")


# Key and gate, disable the sentry, turn south in the west gallery,
# cross the pad deck, recenter, jump the high step, then use the exit.
RELAY_ROUTE = [(1, 16), (64, 1), (128, 17), (1, 21), (32, 16),
               (1, 22), (4, 21), (8, 10), (1, 13), (513, 1), (1, 17), (64, 1)]

# Let the sentry charge, pause on each pad and wait out the red grid.
RELAY_WALK = [(0, 9), (1, 16), (0, 9), (64, 1), (0, 17), (128, 17),
              (1, 21), (32, 16), (0, 6), (1, 22), (0, 12), (4, 21),
              (0, 7), (8, 10), (0, 8), (1, 13), (0, 6), (513, 1),
              (1, 17), (0, 6), (64, 1)]
