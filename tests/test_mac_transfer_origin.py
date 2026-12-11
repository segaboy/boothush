"""Bounded 68000 data-bus histories preceding a stopped PC in generated ROMs."""

import struct

from test_boot import BootHushTestCase, ROM_ENTRY, make_rom
import test_pc286


DROP_OVERLAY = bytes.fromhex('13fc000000effffe 13fc001000efe7fe')
TARGET = 0x400340
SLOT = 0x0580
SPIN = bytes.fromhex('60fe')


def read_event(step, address, width=2):
    return dict(step=step, address=address, width=width)


class MacTransferOriginTests(BootHushTestCase):
    def install(self, setup, program):
        image = make_rom(DROP_OVERLAY + setup + program)
        image[0x340:0x342] = SPIN
        self.rom.write_bytes(image)
        return ROM_ENTRY + len(DROP_OVERLAY) + len(setup)

    def cycle_at(self, address):
        result = self.boot('--until-pc', hex(address))
        self.assertEqual(result['pc'], address)
        return result['cycles']

    def observation(self, start_cycle, *stop, **kwargs):
        plain = self.boot(*stop, **kwargs)
        observed = self.boot(*stop, '--mac-transfer-origin', str(start_cycle), **kwargs)
        transfer = observed.pop('mac_transfer')
        self.assertEqual(observed, plain)
        return transfer

    def assert_transfer(self, result, start, steps, kind, reads=(), dropped=0):
        # Exact shape also checks that the observer exposes no contents or registers.
        self.assertEqual(result, dict(from_cycle=start, steps=steps, kind=kind,
                                      reads=list(reads), dropped=dropped))

    def test_absolute_short_slot_before_indirect_jump_and_call(self):
        # MOVE.L #target,(slot).W; MOVEA.L (slot).W,A0; JMP/JSR (A0).
        setup = struct.pack('>HIH', 0x21FC, TARGET, SLOT)
        for opcode, kind in ((0x4ED0, 'jmp_indirect'), (0x4E90, 'jsr_indirect')):
            with self.subTest(kind=kind):
                load = self.install(setup, struct.pack('>HHH', 0x2078, SLOT, opcode))
                start = self.cycle_at(load)
                stop = ('--until-pc-sequence', f'{load:#x}:{TARGET:#x}')
                result = self.observation(start, *stop)
                self.assert_transfer(result, start, 2, kind,
                                     [read_event(1, SLOT), read_event(1, SLOT + 2)])
                # A cycle inside the MOVEA excludes both of its bus reads.
                self.assertLess(start + 1, self.cycle_at(load + 4))
                self.assert_transfer(self.observation(start + 1, *stop), start + 1, 1, kind)

    def test_direct_pc_relative_branch_and_fallthrough(self):
        first = ROM_ENTRY + len(DROP_OVERLAY)
        relative = TARGET - (first + 2)
        cases = [(struct.pack('>HI', 0x4EF9, TARGET), TARGET, 'jmp_direct'),
                 (struct.pack('>HI', 0x4EB9, TARGET), TARGET, 'jsr_direct'),
                 (struct.pack('>Hh', 0x4EFA, relative), TARGET, 'jmp_pc_relative'),
                 (struct.pack('>Hh', 0x4EBA, relative), TARGET, 'jsr_pc_relative'),
                 (bytes.fromhex('6002 4e71 60fe'), first + 4, 'branch'),
                 (bytes.fromhex('6102 4e71 60fe'), first + 4, 'bsr'),
                 (bytes.fromhex('4e71 60fe'), first + 2, 'other')]
        for program, target, kind in cases:
            with self.subTest(kind=kind):
                self.install(b'', program)
                start = self.cycle_at(first)
                self.assert_transfer(self.observation(start, '--until-pc', hex(target)),
                                     start, 1, kind)

    def test_indirect_zero_after_unrelated_read(self):
        # A byte read from another slot precedes a cleared pointer load and JSR.
        # Stop before the first instruction at the zero destination executes.
        program = struct.pack('>HHHHH', 0x1038, SLOT + 8, 0x2078, SLOT, 0x4e90)
        first = self.install(b'', program)
        start = self.cycle_at(first)
        result = self.observation(start, '--until-pc-sequence', f'{first:#x}:0')
        self.assert_transfer(result, start, 3, 'jsr_indirect',
                             [read_event(1, SLOT + 8, 1), read_event(2, SLOT),
                              read_event(2, SLOT + 2)])

    def test_return_reads_actual_stack_words(self):
        # Construct a return address and, for RTE/RTR, a status word on the stack.
        push_pc = struct.pack('>HI', 0x4879, TARGET)  # PEA target.L
        push_sr = bytes.fromhex('3f3c 2700')
        for opcode, kind, extra in (('4e75', 'rts', b''), ('4e73', 'rte', push_sr),
                                    ('4e77', 'rtr', push_sr)):
            with self.subTest(kind=kind):
                transfer = self.install(push_pc + extra, bytes.fromhex(opcode))
                start = self.cycle_at(transfer)
                result = self.observation(start, '--until-pc', hex(TARGET))
                self.assert_transfer(result, start, 1, kind,
                                     [read_event(1, addr) for addr in
                                      range(0x3FFA if extra else 0x3FFC, 0x4000, 2)])

    def test_write_history_is_optional_and_has_its_own_capacity(self):
        word_stores = b''.join(struct.pack('>HH', 0x31c0, SLOT + i*2) for i in range(40))
        # MOVE.B D0,(slot).W, MOVE.W (slot).W,D0, then forty word writes.
        program = struct.pack('>4H', 0x11c0, SLOT, 0x3038, SLOT) + word_stores
        first = self.install(b'', program + SPIN)
        start = self.cycle_at(first)
        end = ('--until-pc', hex(first + len(program)), '--mac-transfer-origin', str(start))
        ordinary = self.boot(*end)
        observed = self.boot(*end, '--mac-transfer-writes', '1')
        report = observed['mac_transfer']
        self.assertEqual(report.pop('writes_dropped'), 9)
        self.assertEqual(report.pop('writes'), [read_event(i + 3, SLOT + i*2) for i in range(8, 40)])
        self.assertEqual(observed, ordinary)
        self.assertEqual(report['reads'], [read_event(2, SLOT)])
        self.assertEqual(report['dropped'], 0)

        # Starting inside the preceding byte-store instruction excludes it.
        pre = ('--until-pc', hex(first + 8), '--mac-transfer-writes', '1')
        for offset, expected in ((0, [read_event(1, SLOT, 1)]), (1, [])):
            row = self.boot(*pre, '--mac-transfer-origin', str(start + offset))
            self.assertEqual(row['mac_transfer']['writes'], expected)
            self.assertEqual(row['mac_transfer']['writes_dropped'], 0)

    def test_write_history_requires_an_explicit_transfer_window(self):
        self.install(b'', SPIN)
        for args in (('--mac-transfer-writes', '1'),
                     ('--mac-transfer-writes', '0', '--mac-transfer-origin', '0'),
                     ('--mac-transfer-writes', '1', '--mac-transfer-origin', '0', '--mac-transfer-writes', '1')):
            self.assertEqual(self.boot('--until-pc', hex(TARGET), *args, exit_code=2)['status'], 'error')

    def test_memory_filter_preserves_matching_events_without_unrelated_overflow(self):
        # An unaligned one-byte filter overlaps both word accesses. Neither
        # neighboring byte access matches. Many unrelated reads cannot evict it.
        program = (struct.pack('>4H', 0x3038, SLOT, 0x31c0, SLOT) +
                   b''.join(struct.pack('>HH', 0x1038, 0x600+i) for i in range(40)) +
                   struct.pack('>4H', 0x1038, SLOT, 0x1038, SLOT+2))
        first = self.install(b'', program + SPIN)
        start = self.cycle_at(first)
        stop = ('--until-pc', hex(first+len(program)), '--mac-transfer-origin', str(start),
                '--mac-transfer-writes', '1')
        plain = self.boot(*stop)
        filtered = self.boot(*stop, '--mac-transfer-memory', f'{SLOT+1}:1')
        trace = filtered.pop('mac_transfer')
        plain.pop('mac_transfer')
        self.assertEqual(filtered, plain)
        self.assertEqual(trace['memory_filter'], dict(address=SLOT+1, length=1))
        self.assertEqual(trace['reads'], [read_event(1, SLOT)])
        self.assertEqual(trace['writes'], [read_event(2, SLOT)])
        self.assertEqual((trace['dropped'], trace['writes_dropped']), (0, 0))
        self.assertEqual(trace['steps'], 44)
        empty = self.boot(*stop, '--mac-transfer-memory', '0xffffff:1')['mac_transfer']
        self.assertEqual((empty['reads'], empty['writes']), ([], []))

    def test_memory_filter_requires_a_valid_range_and_transfer_window(self):
        self.install(b'', SPIN)
        for value in ('0:0', '0x1000000:1', '0xffffff:2', '0:4294967295', '-1:1', '0:1:2'):
            self.assertEqual(self.boot('--until-pc', hex(TARGET), '--mac-transfer-origin', '0',
                                       '--mac-transfer-memory', value, exit_code=2)['status'], 'error')
        for extra in ((), ('--mac-transfer-origin', '0', '--mac-transfer-memory', '1:1')):
            self.assertEqual(self.boot('--until-pc', hex(TARGET), '--mac-transfer-memory', '0:1',
                                       *extra, exit_code=2)['status'], 'error')

    def test_completed_line_a_delivery_and_timer_interrupt(self):
        # Both vectors lead to the same loop. Synchronous Line A has an observable
        # entry boundary. IRQ delivery costs zero cycles in this timing profile, so
        # the PC stop first sees the handler after its BRA.S has run once.
        for vector, kind, later_steps, program in (
                (10, 'exception', 0, bytes.fromhex('a000')),
                (25, 'branch', 1, bytes.fromhex('13fc000800efe9fe 13fc000000efebfe '
                                                '13fc00c000effdfe 46fc2000 60fe'))):
            with self.subTest(vector=vector):
                start_pc = self.install(struct.pack('>HII', 0x23FC, TARGET, 4 * vector),
                                        program)
                start = self.cycle_at(start_pc)
                result = self.observation(start, '--until-pc', hex(TARGET))
                steps = result['steps']
                delivery_step = steps - later_steps
                self.assertGreaterEqual(delivery_step, 1)
                self.assert_transfer(result, start, steps, kind,
                                     [read_event(delivery_step, 4 * vector),
                                      read_event(delivery_step, 4 * vector + 2)])

    def test_overflow_keeps_last_32_reads_in_time_order(self):
        # Distinct byte reads from successive addresses make dropped and reordered events visible.
        reads = b''.join(struct.pack('>HH', 0x1038, 0x0600 + i) for i in range(36))
        first = self.install(b'', reads + struct.pack('>HI', 0x4EF9, TARGET))
        start = self.cycle_at(first)
        result = self.observation(start, '--until-pc', hex(TARGET))
        self.assert_transfer(result, start, 37, 'jmp_direct',
                             [read_event(i + 1, 0x0600 + i, 1) for i in range(4, 36)], 4)

    def test_empty_window_and_unreached_stops(self):
        self.install(b'', SPIN)
        for start in (0, 1500):
            with self.subTest(start=start):
                result = self.observation(start, '--until-pc', hex(ROM_ENTRY))
                self.assert_transfer(result, start, 0, None)
        self.assertIsNone(self.observation(0, '--until-pc', hex(TARGET), exit_code=1))
        self.assertIsNone(self.observation(0, '--until-pc-sequence',
                                          f'{ROM_ENTRY:#x}:{TARGET:#x}', exit_code=1))

    def test_options_require_mac_pc_stop_and_valid_budget(self):
        for args in (('--mac-transfer-origin', '0'),
                     ('--until', '0xb00:1:1', '--mac-transfer-origin', '0'),
                     ('--until-pc', '0', '--mac-transfer-origin', '-1'),
                     ('--until-pc', '0', '--mac-transfer-origin', '2001'),
                     ('--until-pc', '0', '--mac-transfer-origin', '0', '--mac-transfer-origin', '0')):
            with self.subTest(args=args):
                self.assertEqual(self.boot(*args, exit_code=2)['status'], 'error')
        result = test_pc286.Pc286Tests.boot(self, test_pc286.make_rom(b'\xf4'),
                                            '--until-pc', '0xf0000',
                                            '--mac-transfer-origin', '0', exit_code=2)
        self.assertEqual(result['status'], 'error')
