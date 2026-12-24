"""Desktop audio tests. Neither a real mixer nor a sound device is opened."""
import ctypes as c
import errno
from pathlib import Path
import struct
import sys
import threading
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from desktop import sound


class AudioTests(unittest.TestCase):
    def test_windows_submissions_keep_their_own_storage(self):
        win = Mock()
        for fn in (win.waveOutOpen, win.waveOutPrepareHeader, win.waveOutUnprepareHeader):
            fn.return_value = 0
        blocks = []

        def submit(device, ptr, size):
            self.assertEqual(size, c.sizeof(sound._Header))
            hdr = c.cast(ptr, c.POINTER(sound._Header)).contents
            hdr.flags |= 0x10
            blocks.append(hdr)
            return 0

        win.waveOutWrite.side_effect = submit
        with patch.object(c, "WinDLL", return_value=win, create=True):
            out = sound._WaveOut()
            self.assertEqual(win.waveOutOpen.call_args.args[2],
                             struct.pack("<HHIIHHH", 1, 1, 44100, 88200, 2, 16, 0))
            for n in range(len(out.slots)):
                self.assertEqual(out.push(struct.pack("<hh", n, -n)), 2)
            self.assertEqual(out.push(b"\0\0"), 0)
            for n, hdr in enumerate(blocks):
                self.assertEqual(c.string_at(hdr.data, hdr.length), struct.pack("<hh", n, -n))
            blocks[0].flags = 0
            self.assertEqual(out.push(b"\x80\x00"), 1)
            out.close()
            win.waveOutReset.assert_called_once()
            self.assertEqual(win.waveOutUnprepareHeader.call_count, len(out.slots))
            win.waveOutClose.assert_called_once()
            stereo = sound._WaveOut(2)
            self.assertEqual(win.waveOutOpen.call_args.args[2],
                             struct.pack("<HHIIHHH", 1, 2, 44100, 176400, 4, 16, 0))
            self.assertEqual(stereo.push(struct.pack("<4h", 1, -1, 2, -2)), 2)
            stereo.close()

    def test_windows_setup_error_releases_prepared_headers(self):
        win = Mock()
        win.waveOutOpen.return_value = win.waveOutUnprepareHeader.return_value = 0
        win.waveOutPrepareHeader.side_effect = [0, 5]
        with patch.object(c, "WinDLL", return_value=win, create=True), self.assertRaises(OSError):
            sound._WaveOut()
        win.waveOutUnprepareHeader.assert_called_once()
        win.waveOutClose.assert_called_once()

    def test_linux_interleaved_playback_recovers_from_an_underrun(self):
        api = Mock()
        api.snd_pcm_open.return_value = api.snd_pcm_set_params.return_value = 0
        api.snd_pcm_recover.return_value = 0
        api.snd_pcm_writei.side_effect = [-errno.EAGAIN, -errno.EPIPE, 2, 1]
        with patch.object(c, "CDLL", return_value=api):
            out = sound._Alsa()
            self.assertEqual(api.snd_pcm_set_params.call_args.args[2:], (3, 1, 44100, 1, 60000))
            block = b"\xff\x7f\x00\x80"
            self.assertEqual(out.push(block), 0)
            self.assertEqual(out.push(block), 2)
            self.assertEqual(out.push(block), 1)
            api.snd_pcm_recover.assert_called_once_with(out.device, -errno.EPIPE, 1)
            api.snd_pcm_writei.assert_called_with(out.device, block, 2)
            out.close()
            api.snd_pcm_drop.assert_called_once()
            api.snd_pcm_close.assert_called_once()
            api.snd_pcm_writei.side_effect = [1]
            stereo = sound._Alsa(2)
            self.assertEqual(api.snd_pcm_set_params.call_args.args[2:], (3, 2, 44100, 1, 60000))
            self.assertEqual(stereo.push(block), 1)
            api.snd_pcm_writei.assert_called_with(stereo.device, block, 1)
            stereo.close()

    def test_pending_device_does_not_block_and_the_queue_is_bounded(self):
        opening = threading.Event()
        received = threading.Event()
        device = Mock()

        def deferred_open(channels):
            opening.wait(2)
            return device

        def consume(block):
            received.set()
            return len(block) // 4

        device.push.side_effect = consume
        with patch.object(sound, "_device", side_effect=deferred_open):
            speaker = sound.AudioOutput(2)
            try:
                # Four blocks wait, two are lost. A stereo frame has four bytes.
                speaker.write(b"\0" * (6 * 4 * sound.BLOCK_FRAMES))
                self.assertEqual(speaker.dropped_frames, 2 * sound.BLOCK_FRAMES)
                opening.set()
                self.assertTrue(received.wait(2))
            finally:
                opening.set()
                speaker.close()
            speaker.close()
            self.assertIsNone(speaker.error)
            device.close.assert_called_once()

    def test_missing_device_or_write_failure_mutes_the_session(self):
        broken = Mock()
        broken.push.side_effect = OSError("write failed")
        for factory in (Mock(side_effect=OSError("no mixer")), Mock(return_value=broken)):
            with patch.object(sound, "_device", factory):
                speaker = sound.AudioOutput()
                speaker.write(b"\0\0")
                speaker._thread.join(2)
                self.assertTrue(speaker.error.startswith("Muted"))
                speaker.write(b"\0\0")
                speaker.close()
        broken.close.assert_called_once()


if __name__ == "__main__":
    unittest.main()
