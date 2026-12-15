"""Assemble the original Tideworks interaction rules for the guest's Quake VM subset."""

import struct


DONE, STORE_F, RETURN, IF, IFNOT, GOTO = 0, 31, 43, 49, 50, 61
ZERO = 0
KEY, GATE_OPEN, SKIMMER_KILLED, TOUCHING_KEY, USE_GATE, USE_EXIT = range(28, 34)
ONE, OPEN_GATE, WON, DENIED = range(34, 38)


def _assemble(rows):
    """Resolve function-local labels. Quake branches count from the branch itself."""
    labels = {}
    code = []
    for row in rows:
        if isinstance(row, str):
            if row in labels:
                raise ValueError(f"duplicate label {row}")
            labels[row] = len(code)
        else:
            code.append(row)

    data = bytearray()
    for pc, row in enumerate(code):
        op, *args = row
        if op in (IF, IFNOT, GOTO):
            label = args.pop()
            if label not in labels or labels[label] >= len(code):
                raise ValueError(f"invalid branch target {label}")
            delta = labels[label] - pc
            if not -32768 <= delta <= 32767 or not delta:
                raise ValueError(f"invalid branch displacement to {label}")
            args.append(delta)  # GOTO uses a, IF and IFNOT use b.
        data.extend(struct.pack("<Hhhh", op, *args, *([0] * (3 - len(args)))))
    return data


def build_progs() -> bytes:
    """Return a little-endian v6 program with the Tideworks-specific ABI CRC."""
    statements = bytearray(struct.pack("<Hhhh", DONE, 0, 0, 0))
    functions = bytearray(36)  # Null function.
    strings = bytearray(b"\0")

    def intern(text):
        offset = len(strings)
        strings.extend(text.encode("ascii") + b"\0")
        return offset

    source = intern("tideworks_rules.py")

    def function(name, body):
        functions.extend(struct.pack("<7i8x", len(statements) // 8, 28, 0, 0,
                                     intern(name), source, 0))
        statements.extend(_assemble(body))

    # RETURN copies three words. Clear all of them on every call, including
    # TideTouch where the first word means PICK_KEY and the others stay zero.
    clear = [(STORE_F, ZERO, dest) for dest in (OPEN_GATE, WON, DENIED)]
    function("TideTouch", [
        *clear,
        (IF, KEY, "return"),
        (IFNOT, TOUCHING_KEY, "return"),
        (STORE_F, ONE, OPEN_GATE),
        "return",
        (RETURN, OPEN_GATE),
    ])
    function("TideUse", [
        *clear,
        # A closed gate takes precedence if both interaction flags are set.
        (IFNOT, USE_GATE, "check_exit"),
        (IFNOT, KEY, "deny"),
        (STORE_F, ONE, OPEN_GATE),
        (GOTO, "return"),
        "check_exit",
        (IFNOT, USE_EXIT, "return"),
        (IFNOT, GATE_OPEN, "deny"),
        (IFNOT, SKIMMER_KILLED, "deny"),
        (STORE_F, ONE, WON),
        (GOTO, "return"),
        "deny",
        (STORE_F, ONE, DENIED),
        "return",
        (RETURN, OPEN_GATE),
    ])

    globals_data = bytearray(40 * 4)
    struct.pack_into("<f", globals_data, 4 * ONE, 1.0)
    image = bytearray(15 * 4)

    def lump(data, stride):
        image.extend(bytes(-len(image) % 4))
        offset = len(image)
        image.extend(data)
        return offset, len(data) // stride

    header = (6, 0x5449, *lump(statements, 8),
              *lump(b"", 8), *lump(b"", 8),  # No global or field definitions.
              *lump(functions, 36), *lump(strings, 1), *lump(globals_data, 4), 0)
    struct.pack_into("<15i", image, 0, *header)
    return bytes(image)
