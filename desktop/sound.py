"""Optional 44.1 kHz monitor, mono or stereo, for explicit desktop play sessions only."""
import ctypes as c
import errno
import queue
import struct
import sys
import threading


RATE = 44100
BLOCK_FRAMES = RATE // 50  # at most 20 ms per submission


class _Header(c.Structure):
    # WAVEHDR uses pointer-sized user and reserved fields on Win64.
    _fields_ = [
        ("data", c.c_void_p), ("length", c.c_uint32), ("recorded", c.c_uint32),
        ("user", c.c_size_t), ("flags", c.c_uint32), ("loops", c.c_uint32),
        ("next", c.c_void_p), ("reserved", c.c_size_t),
    ]


class _WaveOut:
    # As in board_play_sound.h, retain buffers if a broken driver still owns them.
    _retired = []

    def __init__(self, channels=1):
        self.frame = 2 * channels
        self.api = api = c.WinDLL("winmm.dll")
        api.waveOutOpen.argtypes = [c.POINTER(c.c_void_p), c.c_uint, c.c_char_p,
                                    c.c_size_t, c.c_size_t, c.c_uint]
        for op in (api.waveOutPrepareHeader, api.waveOutWrite, api.waveOutUnprepareHeader):
            op.argtypes = [c.c_void_p, c.POINTER(_Header), c.c_uint]
        api.waveOutReset.argtypes = api.waveOutClose.argtypes = [c.c_void_p]
        self.device = c.c_void_p()
        self.slots = []
        fmt = struct.pack("<HHIIHHH", 1, channels, RATE, self.frame * RATE, self.frame, 16, 0)
        self._check(api.waveOutOpen(c.byref(self.device), 0xffffffff, fmt, 0, 0, 0))
        try:
            for _ in range(6):
                buffer = c.create_string_buffer(BLOCK_FRAMES * self.frame)
                header = _Header(c.addressof(buffer), len(buffer))
                self._check(api.waveOutPrepareHeader(self.device, c.byref(header), c.sizeof(header)))
                self.slots.append((header, buffer))
        except Exception:
            self.close()
            raise

    @staticmethod
    def _check(code):
        if code:
            raise OSError(f"Windows audio error {code}")

    def push(self, block):
        for header, buffer in self.slots:
            if header.flags & 0x10:  # WHDR_INQUEUE
                continue
            c.memmove(buffer, block, len(block))
            header.length = len(block)
            self._check(self.api.waveOutWrite(self.device, c.byref(header), c.sizeof(header)))
            return len(block) // self.frame
        return 0

    def close(self):
        self.api.waveOutReset(self.device)
        for header, buffer in self.slots:
            if self.api.waveOutUnprepareHeader(self.device, c.byref(header), c.sizeof(header)):
                self._retired.append((header, buffer))
        self.api.waveOutClose(self.device)


class _Alsa:
    def __init__(self, channels=1):
        self.frame = 2 * channels
        self.api = api = c.CDLL("libasound.so.2")
        api.snd_pcm_open.argtypes = [c.POINTER(c.c_void_p), c.c_char_p, c.c_int, c.c_int]
        api.snd_pcm_set_params.argtypes = [c.c_void_p, c.c_int, c.c_int, c.c_uint,
                                           c.c_uint, c.c_int, c.c_uint]
        api.snd_pcm_writei.argtypes = [c.c_void_p, c.c_char_p, c.c_ulong]
        api.snd_pcm_writei.restype = c.c_long
        api.snd_pcm_recover.argtypes = [c.c_void_p, c.c_int, c.c_int]
        api.snd_pcm_drop.argtypes = api.snd_pcm_close.argtypes = [c.c_void_p]
        api.snd_strerror.argtypes, api.snd_strerror.restype = [c.c_int], c.c_char_p
        self.device = c.c_void_p()
        self._check(api.snd_pcm_open(c.byref(self.device), b"default", 0, 1))  # nonblocking playback
        try:
            # S16_LE or S16_BE, RW_INTERLEAVED, software resampling, 60 ms buffer.
            fmt = 2 if sys.byteorder == "little" else 3
            self._check(api.snd_pcm_set_params(self.device, fmt, 3, channels, RATE, 1, 60000))
        except Exception:
            api.snd_pcm_close(self.device)
            raise

    def _check(self, code):
        if code < 0:
            raise OSError(self.api.snd_strerror(code).decode(errors="replace"))

    def push(self, block):
        frames = len(block) // self.frame
        count = self.api.snd_pcm_writei(self.device, block, frames)
        if count < 0 and count != -errno.EAGAIN:
            self._check(self.api.snd_pcm_recover(self.device, count, 1))
            count = self.api.snd_pcm_writei(self.device, block, frames)
        if count == -errno.EAGAIN:
            return 0
        self._check(count)
        return count  # Any unsent suffix is counted as dropped.

    def close(self):
        self.api.snd_pcm_drop(self.device)
        self.api.snd_pcm_close(self.device)


def _device(channels):
    if sys.platform == "win32":
        return _WaveOut(channels)
    if sys.platform.startswith("linux"):
        return _Alsa(channels)
    raise OSError("no audio backend on this system")


class AudioOutput:
    """Best-effort playback. The emulation and Tk loop never wait on the mixer."""
    def __init__(self, channels=1):
        self.channels, self.frame = channels, 2 * channels
        self.error = None
        self._overflow = self._busy = 0
        self._blocks = queue.Queue(maxsize=4)
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._stream, name="BootHush PCM", daemon=True)
        try:
            self._thread.start()
        except RuntimeError as exc:
            self.error = f"Muted — {exc}"

    @property
    def dropped_frames(self):
        return self._overflow + self._busy

    def write(self, pcm):
        if self._stop.is_set() or self.error:
            return
        if len(pcm) % self.frame:
            self.error = "Muted — incomplete 16-bit sample"
            self._stop.set()
            return
        block = BLOCK_FRAMES * self.frame
        for offset in range(0, len(pcm), block):
            try:
                self._blocks.put_nowait(bytes(pcm[offset:offset + block]))
            except queue.Full:
                self._overflow += (len(pcm) - offset) // self.frame
                break

    def _stream(self):
        try:
            out = _device(self.channels)
            try:
                while not self._stop.is_set():
                    try:
                        block = self._blocks.get(timeout=0.025)
                    except queue.Empty:
                        continue
                    if self._stop.is_set():
                        break
                    self._busy += len(block) // self.frame - out.push(block)
            finally:
                out.close()
        except Exception as exc:
            self.error = f"Muted — {exc}"

    def close(self):
        self._stop.set()
        if self._thread.is_alive():
            self._thread.join(timeout=0.25)
