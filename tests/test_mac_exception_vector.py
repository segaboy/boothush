"""Exception delivery and ordinary control flow into the same generated ROM handler."""

import struct

from test_boot import BootHushTestCase, ROM_ENTRY, make_rom
import test_pc286


HANDLER = 0x400220
SPIN = bytes.fromhex('60fe')
SKIP_OPCODE_AND_RETURN = bytes.fromhex('54af 0002 4e73')  # ADDQ.L #2,2(SP); RTE


def vector_rom(program, vectors, handler=SPIN):
    # Drop the startup overlay, then install vectors in low RAM.
    setup = bytearray.fromhex('13fc000000effffe 13fc001000efe7fe')
    for vector, target in vectors.items():
        setup.extend(struct.pack('>HII', 0x23FC, target, 4 * vector))
    image = make_rom(setup + program)
    image[0x220:0x220 + len(handler)] = handler
    return image


class MacExceptionVectorTests(BootHushTestCase):
    def observation(self, count, last, entry, *args, **kwargs):
        plain = self.boot(*args, **kwargs)
        observed = self.boot(*args, '--mac-exception-vector', '1', **kwargs)
        self.assertEqual(observed.pop('mac_exception'),
                         dict(count=count, last_vector=last, entry_vector=entry))
        self.assertEqual(observed, plain)
        return plain

    def test_three_exceptions_share_one_handler(self):
        vectors = dict.fromkeys((3, 4, 10), HANDLER)
        for vector, opcode in ((4, '4afc'), (10, 'a000')):
            with self.subTest(vector=vector):
                self.rom.write_bytes(vector_rom(bytes.fromhex(opcode) + SPIN, vectors))
                result = self.observation(1, vector, vector, '--until-pc', hex(HANDLER))
                self.assertEqual((result['status'], result['pc']), ('condition_met', HANDLER))

        # Run MOVE.W ($B01).L,D0 from RAM. In the current timing profile,
        # delivering this address error advances zero cycles. The step limit
        # can sample that precise entry. A cycle-based PC stop first sees
        # the same handler after its loop executes.
        program = bytes.fromhex('23fc3039000000001800 33fc0b0100001804 4ef900001800')
        self.rom.write_bytes(vector_rom(program, vectors))
        at_entry = self.observation(1, 3, 3, '--until-mac-ram-steps', '0x1800:2:1')
        after_loop = self.observation(1, 3, None, '--until-pc', hex(HANDLER))
        self.assertEqual(at_entry['pc'], HANDLER)
        self.assertEqual(after_loop['pc'], HANDLER)
        self.assertLess(at_entry['cycles'], after_loop['cycles'])

    def test_reset_and_direct_jump_have_no_delivery(self):
        jump = struct.pack('>HI', 0x4EF9, HANDLER)
        self.rom.write_bytes(vector_rom(jump, {4: HANDLER}))
        for stop in (ROM_ENTRY, HANDLER):
            with self.subTest(stop=stop):
                self.observation(0, None, None, '--until-pc', hex(stop))

    def test_rte_then_jump_back_to_same_handler(self):
        jump = struct.pack('>HI', 0x4EF9, HANDLER)
        self.rom.write_bytes(vector_rom(bytes.fromhex('a000') + jump,
                                        {10: HANDLER}, SKIP_OPCODE_AND_RETURN))
        sequence = f'{HANDLER:#x}:{HANDLER:#x}'
        result = self.observation(1, 10, None, '--until-pc-sequence', sequence)
        self.assertEqual(result['pc_sequence']['count'], 2)

    def test_later_delivery_replaces_last_vector(self):
        self.rom.write_bytes(vector_rom(bytes.fromhex('a000 4afc') + SPIN,
                                        {4: HANDLER, 10: HANDLER}, SKIP_OPCODE_AND_RETURN))
        result = self.observation(2, 4, 4, '--until-pc', hex(HANDLER),
                                  '--until-pc-visits', '2')
        self.assertEqual(result['status'], 'condition_met')

    def test_host_fault_and_failed_handler_fetch(self):
        for program in ('13fc 0001 0080 0000', '4afc'):
            with self.subTest(program=program):
                self.rom.write_bytes(vector_rom(bytes.fromhex(program), {4: 0x800000}))
                result = self.observation(0, None, None, exit_code=1)
                self.assertEqual(result['status'], 'machine_fault')

    def test_level_one_timer_interrupt_is_asynchronous(self):
        # Arm VIA T1, enable its interrupt and lower the 68000 IRQ mask.
        program = bytes.fromhex('13fc 0008 00ef e9fe 13fc 0000 00ef ebfe '
                                '13fc 00c0 00ef fdfe 46fc 2000 60fe')
        self.rom.write_bytes(vector_rom(program, {25: HANDLER}))
        result = self.observation(0, None, None, '--until-pc', hex(HANDLER))
        self.assertEqual(result['status'], 'condition_met')

        # An odd IRQ handler address produces a real address error, and the
        # CPU executes the first instruction of that handler in the same step.
        self.rom.write_bytes(vector_rom(program, {25: HANDLER + 1, 3: HANDLER},
                                        bytes.fromhex('4e71 60fe')))
        result = self.observation(1, 3, None, '--until-pc', hex(HANDLER + 2))
        self.assertEqual(result['status'], 'condition_met')

    def test_invalid_options(self):
        for tail in (('0',), ('2',), ('1', '--mac-exception-vector', '1')):
            with self.subTest(tail=tail):
                self.assertEqual(self.boot('--mac-exception-vector', *tail, exit_code=2)['status'],
                                 'error')
        result = test_pc286.Pc286Tests.boot(self, test_pc286.make_rom(b'\xf4'),
                                            '--mac-exception-vector', '1', exit_code=2)
        self.assertEqual(result['status'], 'error')
