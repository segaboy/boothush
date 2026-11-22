from test_boot import BootHushTestCase, make_rom, ROM_ENTRY
import test_pc286


class PcSequenceTests(BootHushTestCase):
    def sequence(self, addresses, *args, **kwargs):
        return self.boot('--until-pc-sequence', ':'.join(hex(pc) for pc in addresses),
                         *args, **kwargs)

    def call_loop(self):
        # Original fixture: MOVEQ #0,D0; BSR add2; ADDQ #1,D0; BRA call;
        # add2: ADDQ #2,D0; RTS. No external firmware or executable bytes.
        self.rom.write_bytes(make_rom(bytes.fromhex('13fc000000effffe 13fc001000efe7fe 7000 6104 5280 60fa 5480 4e75')))

    def test_mac_call_return_order_in_one_run(self):
        self.call_loop()
        path = [0x40011c, 0x400118, 0x40011c, 0x400118]
        result = self.sequence(path, '--mac-cpu-state', '1')
        sequence = result.pop('pc_sequence')
        self.assertEqual(sequence['addresses'], path)
        self.assertEqual(sequence['count'], len(path))
        self.assertEqual(len(sequence['cycles']), len(path))
        self.assertTrue(all(a < b for a, b in zip(sequence['cycles'], sequence['cycles'][1:])))
        self.assertEqual(sequence['cycles'][-1], result['cycles'])
        self.assertEqual(result['cpu']['d'][0], 5)
        # Each retained cycle selects exactly the same boundary on a fresh run;
        # the final complete state matches, but the sequence itself uses one run.
        for pc, cycle in zip(path, sequence['cycles']):
            control = self.boot('--until-pc', hex(pc), '--until-pc-after', str(cycle), '--mac-cpu-state', '1')
            self.assertEqual(control['cycles'], cycle)
        self.assertEqual(control, result)
        self.assertEqual(self.sequence(path, '--mac-cpu-state', '1'), dict(result, pc_sequence=sequence))

    def test_reset_single_repeated_and_maximum_sequences(self):
        self.call_loop()
        result = self.sequence([ROM_ENTRY])
        observed = result.pop('pc_sequence')
        self.assertEqual(result, self.boot('--until-pc', hex(ROM_ENTRY)))
        self.assertEqual(observed, dict(addresses=[ROM_ENTRY], count=1, cycles=[result['cycles']]))
        result = self.sequence([0x40011c] * 32, '--mac-cpu-state', '1', cycles=10000)
        observed = result['pc_sequence']
        self.assertEqual(observed['count'], 32)
        self.assertEqual(len(set(observed['cycles'])), 32)
        self.assertEqual(result['cpu']['d'][0], 93)
        counted = self.boot('--until-pc', '0x40011c', '--until-pc-visits', '32', '--mac-cpu-state', '1', cycles=10000)
        counted.pop('pc_visits')
        result.pop('pc_sequence')
        self.assertEqual(result, counted)

    def test_threshold_budget_and_order_refusal(self):
        self.call_loop()
        path = [0x40011c, 0x400118]
        first = self.sequence(path)
        threshold = first['pc_sequence']['cycles'][0]
        self.assertEqual(first, self.sequence(path, '--until-pc-after', str(threshold)))
        later = self.sequence(path, '--until-pc-after', str(first['cycles']))
        self.assertGreater(later['pc_sequence']['cycles'][0], first['cycles'])
        self.assertEqual(first, self.sequence(path, cycles=first['cycles']))
        partial = self.sequence([0x40011c, ROM_ENTRY], exit_code=1)
        self.assertEqual((partial['status'], partial['pc_sequence']['count']), ('cycle_limit', 1))
        self.assertEqual(partial['pc_sequence']['cycles'], [threshold])
        missed = self.sequence([0x400200, 0x40011c], exit_code=1)
        self.assertEqual(missed['pc_sequence'], dict(addresses=[0x400200, 0x40011c], count=0, cycles=[]))

    def test_pc286_call_return_and_halt_not_a_visit(self):
        # Two original CALLs to the same RET; HLT leaves PC at the RET address.
        image = test_pc286.make_rom(bytes.fromhex('e80400 e80100 f4 c3'))
        run = lambda *args, **kwargs: test_pc286.Pc286Tests.boot(self, image, *args, **kwargs)
        addresses = [0xfffff0, 0xf0007, 0xf0003, 0xf0007, 0xf0006]
        result = run('--until-pc-sequence', ':'.join(hex(pc) for pc in addresses))
        sequence = result.pop('pc_sequence')
        self.assertEqual((sequence['addresses'], sequence['count']), (addresses, len(addresses)))
        self.assertTrue(all(a < b for a, b in zip(sequence['cycles'], sequence['cycles'][1:])))
        self.assertEqual(result, run('--until-pc', '0xf0006'))
        partial = run('--until-pc-sequence', '0xf0007:0xf0007:0xf0007', exit_code=1)
        self.assertEqual((partial['status'], partial['pc_sequence']['count']), ('halted', 2))
        self.assertEqual(partial['pc_sequence']['cycles'], [sequence['cycles'][1], sequence['cycles'][3]])
        missed = run('--until-pc-sequence', '0xf0050', exit_code=1)
        self.assertEqual(missed['pc_sequence'], dict(addresses=[0xf0050], count=0, cycles=[]))

    def test_argument_refusals(self):
        bad = ['', ':', '0:', ':0', '0::1', '-1', 'x', '0x1000000',
               '4294967296', ':'.join(['0'] * 33)]
        for text in bad:
            with self.subTest(text=text):
                result = self.boot('--until-pc-sequence', text, exit_code=2)
                self.assertEqual((result['status'], result['cycles']), ('error', 0))

    def test_fault_preserves_prefix_without_matching_fault_boundary(self):
        self.rom.write_bytes(make_rom(bytes.fromhex('13fc000100800000 60fe')))
        result = self.sequence([ROM_ENTRY, ROM_ENTRY + 8], exit_code=1)
        self.assertEqual(result['status'], 'machine_fault')
        self.assertEqual(result['pc_sequence']['count'], 1)
        self.assertEqual(len(result['pc_sequence']['cycles']), 1)

    def test_combined_stop_and_threshold_refusals(self):
        for conflict in [('--until-pc', '0'), ('--until-pc-visits', '1'),
                         ('--until', '0:1:0'), ('--until-post', '0'),
                         ('--until-mac-ram-steps', '0:2:1'),
                         ('--until-pc-sequence', '0'), ('--until-pc-after', '2001'),
                         ('--until-pc-after', '0', '--until-pc-after', '0')]:
            with self.subTest(conflict=conflict):
                result = self.boot('--until-pc-sequence', '0', *conflict, exit_code=2)
                self.assertEqual((result['status'], result['cycles']), ('error', 0))
