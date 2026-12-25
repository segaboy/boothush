"""Explicit keyboard playtest and a display-free smoke test using the same board API."""
from contextlib import contextmanager
import ctypes as c
from hashlib import sha256
import os
from pathlib import Path
from time import monotonic


class _State(c.Structure):
    """include/boothush/board.h, BH_BOARD_API_VERSION 1."""
    _fields_ = ([(key, c.c_uint32) for key in (
        "size", "button_mask", "buttons", "width", "height", "audio_rate", "audio_pending",
        "terminal_result")] + [(key, c.c_uint64) for key in (
        "deadline_us", "boundary_ns", "ticks", "controls_reads", "publications",
        "last_publication_ns", "trace_dropped")] + [("lock_sha256", c.c_char * 65), ("audio_channels", c.c_uint32)])


def _library(executable):
    override = os.environ.get("BOOTHUSH_BOARD_LIBRARY")
    filename = "boothush_board.dll" if os.name == "nt" else "libboothush_board.so"
    folder = Path(executable).parent
    paths = [Path(override)] if override else [folder / filename, folder.parent / "lib" / filename]
    path = next((p for p in paths if p.is_file()), None)
    if path is None:
        raise FileNotFoundError(f"Missing {filename} for {executable}")
    lib = c.CDLL(str(path.resolve()))
    if lib.bh_board_api_version() != 1:
        raise RuntimeError("BootHush board API v1 required")
    ptr, size = c.c_void_p, c.c_size_t
    lib.bh_board_open.argtypes = [c.c_char_p, c.c_char_p, c.POINTER(ptr), c.c_char_p, size]
    lib.bh_board_close.argtypes = [ptr]
    lib.bh_board_close.restype = None
    lib.bh_board_get_state.argtypes = [ptr, c.POINTER(_State)]
    lib.bh_board_last_error.argtypes = [ptr]
    lib.bh_board_last_error.restype = c.c_char_p
    lib.bh_board_set_buttons.argtypes = [ptr, c.c_uint32]
    lib.bh_board_run_until.argtypes = [ptr, c.c_uint64, c.c_uint64, c.c_uint32]
    for read in (lib.bh_board_read_rgb24, lib.bh_board_read_pcm):
        read.argtypes = [ptr, ptr, size, c.POINTER(size)]
    return lib


class _Board:
    def __init__(self, lib, handle):
        self.lib, self.handle = lib, handle
        self.state = _State(size=c.sizeof(_State))
        self._refresh()
        self.rgb = c.create_string_buffer(self.state.width * self.state.height * 3)
        self.pcm = (c.c_int16 * (2 * self.state.audio_rate * self.state.audio_channels))()

    def _check(self, code):
        if code:
            message = self.lib.bh_board_last_error(self.handle)
            detail = message.decode("utf-8", "replace") if message else "Board API error"
            raise RuntimeError(f"{detail} (code {code})")

    def _refresh(self):
        self._check(self.lib.bh_board_get_state(self.handle, c.byref(self.state)))

    def set_buttons(self, buttons):
        if type(buttons) is not int or buttons & ~self.state.button_mask:
            raise ValueError("Input uses buttons unavailable on this board")
        if self.state.buttons != buttons:
            self._check(self.lib.bh_board_set_buttons(self.handle, buttons))
            self.state.buttons = buttons

    def step(self, deadline_us):
        """Advance to an absolute deadline. Return new pixels and drain all PCM, even muted."""
        old = self.state.publications
        self._check(self.lib.bh_board_run_until(self.handle, deadline_us, 50_000_000, 2000))
        self._refresh()
        count = c.c_size_t()
        audio = b""
        if self.state.audio_pending:
            self._check(self.lib.bh_board_read_pcm(self.handle, self.pcm, len(self.pcm), c.byref(count)))
            audio = c.string_at(self.pcm, count.value * c.sizeof(c.c_int16))
        frame = None
        if self.state.publications != old:
            self._check(self.lib.bh_board_read_rgb24(self.handle, self.rgb, len(self.rgb), c.byref(count)))
            if count.value != len(self.rgb):
                raise RuntimeError("Unexpected RGB24 frame size")
            frame = self.rgb.raw
        return frame, audio


@contextmanager
def _session(bh, path):
    with bh.open_cartridge(path) as cart:
        lib = _library(bh.executable)
        handle, error = c.c_void_p(), c.create_string_buffer(2048)
        code = lib.bh_board_open(str(cart.board).encode(), str(cart.images).encode(),
                                 c.byref(handle), error, len(error))
        if code:
            raise RuntimeError("Could not load game: " + error.value.decode("utf-8", "replace"))
        try:
            yield _Board(lib, handle), cart.manifest
        finally:
            lib.bh_board_close(handle)


def smoke(bh, path, *, until_us=650_000, buttons=0):
    """Exercise the playtest path without opening a window or polling any input device."""
    if type(until_us) is not int or not 1 <= until_us <= 10_000_000:
        raise ValueError("Use a guest duration of 1 to 10000000 microseconds")
    with _session(bh, path) as (board, _):
        board.set_buttons(buttons)
        state = board.state
        end = monotonic() + 20
        frame, pcm, samples = None, sha256(), 0
        while state.deadline_us < until_us:
            if monotonic() >= end:
                raise TimeoutError("Playtest exceeded the 20-second wall time budget")
            pixels, audio = board.step(min(state.deadline_us + 16_667, until_us))
            if pixels:
                frame = pixels
            pcm.update(audio)
            samples += len(audio) // 2 // max(1, state.audio_channels)
        return dict(until_us=state.deadline_us, ticks=state.ticks, controls_reads=state.controls_reads,
                    published_frames=state.publications, width=state.width, height=state.height,
                    rgb_sha256=sha256(frame).hexdigest() if frame else None, audio_samples=samples,
                    pcm_sha256=pcm.hexdigest() if samples else None)


_KEYS = {"w": 1, "up": 1, "s": 2, "down": 2, "a": 4, "d": 8, "left": 16, "right": 32,
         "e": 64, "f": 128, "control_l": 128, "r": 256,
         "shift_l": 1024, "shift_r": 1024, "b": 2048, "c": 4096, "q": 8192}


def _buttons(held, mask):
    value = 0
    for key in held:
        if key == "space":
            value |= 512 if mask & 512 else 64
        else:
            value |= _KEYS.get(key, 0)
    return value & mask


def play(bh, path):
    """Run only in the explicitly launched player process. Return when the user closes it."""
    with _session(bh, path) as (board, manifest):
        if not board.state.width or not board.state.height:
            raise ValueError("This cartridge has no active player display. Use a headless test instead.")
        try:
            import tkinter as tk
        except ImportError as exc:
            raise RuntimeError("Keyboard playtesting requires Python with Tk support") from exc
        try:
            root = tk.Tk()
        except tk.TclError as exc:
            raise RuntimeError(f"Could not open the game display: {exc}") from exc
        output = None
        try:
            if board.state.audio_rate == 44_100:
                if __package__:
                    from .sound import AudioOutput
                else:
                    from sound import AudioOutput
                output = AudioOutput(board.state.audio_channels)
            _window(tk, root, board, manifest, output)
        finally:
            if output is not None:
                output.close()
            root.destroy()


def _window(tk, root, board, manifest, output):
    state = board.state
    width, height = state.width, state.height
    scale = max(1, min(3, (root.winfo_screenwidth() - 80) // width,
                       (root.winfo_screenheight() - 160) // height))
    root.title(f"{manifest['title']}   ·   BootHush playtest")
    root.resizable(False, False)
    screen = tk.Canvas(root, width=width * scale, height=height * scale,
                       bg="#091016", borderwidth=0, highlightthickness=0)
    screen.pack()
    surface = screen.create_image(0, 0, anchor="nw")
    message = screen.create_text(width * scale // 2, height * scale // 2, text="Waiting for first frame",
                                 fill="#d5ebe9", font=("TkDefaultFont", 12, "bold"))
    status = tk.Label(root, bg="#14212d", fg="#e0f4f0", padx=10, pady=9, justify="center",
                      wraplength=width * scale - 20)
    status.pack(fill="x")
    held = set()
    paused = False
    error = None
    next_frame = monotonic()
    sound = None

    def controls(force=False):
        nonlocal sound
        current = (output.error or "Audio on") if output else "No audio"
        if not force and sound == current:
            return
        sound = current
        jump = "jump" if state.button_mask & 512 else "use"
        mode = "P resume" if paused else "P pause"
        more = "Shift hand brake   ·   B look back   ·   C camera   ·   Q display\n" if state.button_mask & 8192 else ""
        status.configure(text=f"WASD move   ·   ← → turn   ·   Space {jump}   ·   E use   ·   F fire\n{more}"
                              f"R restart   ·   {mode}   ·   Esc close   ·   {sound}")

    def release(event=None):
        held.clear()
        board.set_buttons(0)

    def keydown(event):
        nonlocal paused
        key = event.keysym.lower()
        if key == "escape":
            root.quit()
        elif key == "p" and key not in held:
            paused = not paused
            release()
            held.add(key)
            text = "Paused" if paused else ("" if state.publications else "Waiting for first frame")
            screen.itemconfigure(message, text=text)
            controls(force=True)
        elif not paused:
            held.add(key)

    def tick():
        nonlocal next_frame
        if not paused:
            board.set_buttons(_buttons(held, state.button_mask))
            frame, pcm = board.step(state.deadline_us + 16_667)
            if output and pcm and not output.error:
                output.write(pcm)
            if frame:
                ppm = f"P6\n{width} {height}\n255\n".encode() + frame
                photo = tk.PhotoImage(master=root, data=ppm, format="PPM")
                screen.frame = photo.zoom(scale, scale) if scale > 1 else photo
                screen.itemconfigure(surface, image=screen.frame)
                screen.itemconfigure(message, text="")
        controls()  # Audio devices may fail asynchronously, including while paused.
        # Avoid chasing a large backlog after a slow guest or a blocked event loop.
        now = monotonic()
        next_frame = max(next_frame + 1 / 60, now)
        root.after(max(1, round((next_frame - now) * 1000)), tick)

    def failed(kind, exc, traceback):
        nonlocal error
        error = exc
        root.quit()

    root.report_callback_exception = failed
    root.protocol("WM_DELETE_WINDOW", root.quit)
    root.bind("<FocusOut>", release)
    root.bind("<KeyPress>", keydown)
    root.bind("<KeyRelease>", lambda event: held.discard(event.keysym.lower()))
    controls()
    root.after(0, tick)
    root.mainloop()
    if error is not None:
        raise error
