# =============================================================================
# Ignytion IO — DKSF-VP
# Copyright (c) 2026 Ignytion IO. All rights reserved.
# Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
# File        : source_oracle.py
# Created     : 2026-11-13
# Description : Independent spec transcription used only as a test oracle.
# =============================================================================
"""Independent SPEC v1.2.1 transcription, never an emitter input.

Tables: SPEC §§3,7–9 (pp3–4,9–15); behavior: CNT-04..06, CORE-08/12/13,
RST-01/02/04, GPIO-02, SPIM-03/05..07, SPIS-05..07, I2CM-05..07,
I2CS-05..08. Changes require source review, not regeneration from regmap.
"""

ARCHIVE = '9f3124dd0589ded44cc0a01b13fbe8b8a235060b3f1dee470e4b787c6954aa71'
SOURCES = {
    'SPEC': ('Kalam-SoC Specification v0.1.pdf',
             'fa6614cc86fd6af1f50a023a725573bfe05a14e8eb91ea19b8529a16887e09ec'),
    'SWIG': ('Dksf-docs/Kalam-SoC Software Interface and Programming Guide.pdf',
             '0a843bc7237fae8f595207b24912a61788ec9b19a08b4b91e8db1e315ab68a89'),
    'ARCH-VP': ('Dksf-docs/Kalam-SoC Architecture and Virtual Prototype.pdf',
                'aae07e989df0e773c97c0fdde72299e8b56d4ba0d0d85d67d07c0bbc7ffe29dc'),
}

# Physical defaults, independent of the profile that generation consumes.
LAYOUT = [('gpio', 'gpio0', 'gpio', 0), ('counters', 'cnt0', 'counters', 1),
          ('spim', 'spim0', 'spi_master', 2), ('spis', 'spis0', 'spi_slave', 3),
          ('i2cm', 'i2cm0', 'i2c_master', 4), ('i2cs', 'i2cs0', 'i2c_slave', 5),
          ('simctl', 'simctl0', 'simctl', 15)]

COMPUTED = {('gpio', 'IN'): {'DATA'},
    **{('counters', n): {'DATA'} for n in ['CYCLE_LO', 'CYCLE_HI', 'INSTRET_LO', 'INSTRET_HI']},
    ('spim', 'STATUS'): {'BUSY'}, ('spis', 'STATUS'): {'SELECTED'},
    ('i2cm', 'STATUS'): {'BUSY', 'BUS_ACTIVE'}, ('i2cs', 'STATUS'): {'ADDRESSED'}}


def same(left, right):
    """Preserve JSON types: True is not an integer reset/width/count of 1."""
    if type(left) is not type(right):
        return False
    if isinstance(left, dict):
        return left.keys() == right.keys() and all(same(left[k],right[k]) for k in left)
    if isinstance(left, (tuple,list)):
        return len(left)==len(right) and all(same(a,b) for a,b in zip(left,right))
    return left == right


def expected_effects(bank, name):
    read = 'value'
    write = 'ignore_without_read_effect'
    if bank=='gpio':
        if name=='IN': read = 'synchronized_gpio_input'
        write = dict(OUT='assign_gpio_out', OE='assign_gpio_oe', IN=write,
                     OUT_SET='set_gpio_out_bits', OUT_CLR='clear_gpio_out_bits', OUT_TGL='toggle_gpio_out_bits')[name]
        if name in ('OUT_SET','OUT_CLR','OUT_TGL'): read = 'zero'
    elif bank=='counters':
        read = ('return_pre_increment_low_and_latch_matching_pre_increment_high_at_closing_edge'
                if name.endswith('_LO') else 'last_latched_high_half')
    elif bank=='spim':
        if name in ('CTRL','CLKDIV'): write = 'assign_if_not_busy'
        if name=='TXDATA': read,write = 'zero','start_byte_transfer_if_enabled_and_not_busy'
        if name=='RXDATA': read = 'return_old_byte_and_clear_rx_valid_at_closing_edge_completion_wins'
    elif bank=='spis':
        write = ('assign_host_wins_same_cycle' if name.startswith('MBOX') else
                 'assign_cfg_applied_on_next_chip_select_falling_edge_force_mode_zero_under_boot_hold' if name=='CFG' else
                 'clear_host_wrote_where_one_external_write_wins_same_edge')
    elif bank=='i2cm':
        if name in ('CTRL','PRESC'): write = 'assign_if_not_busy'
        if name=='CMD': read,write = 'zero','execute_legal_command_if_enabled_and_not_busy_otherwise_ignore'
        if name=='TXDATA': write = 'assign_even_while_busy_sample_at_write_command_start'
    elif bank=='i2cs':
        write = ('assign_external_master_wins_same_cycle' if name.startswith('REG') else
                 'assign_address_effective_at_next_start' if name=='ADDR' else
                 'clear_master_wrote_where_one_external_write_wins_same_edge')
    elif bank=='simctl':
        read = 'zero'
        write = ('emit_low_byte_in_simulation_ignore_in_silicon' if name=='PUTC' else
                 'end_simulation_zero_pass_other_fail_ignore_in_silicon')
    return read,write


def field(name, width=32, access='rw', lsb=0):
    return (name, lsb, width, access)


def expected_registers():
    """51 tuples: bank, name, offset, access, reset, field tuples."""
    rows = []

    def add(bank, name, offset, access, reset, *fields):
        rows.append((bank, name, offset, access, reset, fields))

    for name, off, access, reset in [('OUT', 0, 'rw', 0), ('OE', 4, 'rw', 0),
            ('IN', 8, 'ro', 0), ('OUT_SET', 12, 'wo', None),
            ('OUT_CLR', 16, 'wo', None), ('OUT_TGL', 20, 'wo', None)]:
        add('gpio', name, off, access, reset, field('DATA', 8, access))
    for i, name in enumerate(['CYCLE_LO', 'CYCLE_HI', 'INSTRET_LO', 'INSTRET_HI']):
        add('counters', name, 4*i, 'ro', 0, field('DATA', 32, 'ro'))
    add('spim', 'CTRL', 0, 'rw', 0, *(field(n, 1, 'rw', i) for i, n in enumerate(
        ['EN', 'CPHA', 'CPOL', 'LSB_FIRST', 'CS_ASSERT', 'CS_SEL'])))
    add('spim', 'CLKDIV', 4, 'rw', 3, field('DIVISOR', 8))
    add('spim', 'TXDATA', 8, 'wo', None, field('DATA', 8, 'wo'))
    add('spim', 'RXDATA', 12, 'ro', 0, field('DATA', 8, 'ro'))
    add('spim', 'STATUS', 16, 'ro', 0, field('BUSY', 1, 'ro'), field('RX_VALID', 1, 'ro', 1))
    for i in range(16):
        add('spis', f'MBOX{i}', 4*i, 'rw', 0, field('DATA'))
    add('spis', 'CFG', 64, 'rw', 0, field('CPHA', 1), field('CPOL', 1, 'rw', 1))
    add('spis', 'STATUS', 68, 'mixed', 0, field('HOST_WROTE', 1, 'w1c'),
        field('SELECTED', 1, 'ro', 1))
    add('i2cm', 'CTRL', 0, 'rw', 0, field('EN', 1))
    add('i2cm', 'PRESC', 4, 'rw', 62, field('PRESCALER', 12))
    add('i2cm', 'CMD', 8, 'wo', None, *(field(n, 1, 'wo', i) for i, n in enumerate(
        ['START', 'STOP', 'WRITE', 'READ', 'NACK'])))
    add('i2cm', 'TXDATA', 12, 'rw', 0, field('DATA', 8))
    add('i2cm', 'RXDATA', 16, 'ro', 0, field('DATA', 8, 'ro'))
    add('i2cm', 'STATUS', 20, 'ro', 0, field('BUSY', 1, 'ro'),
        field('ACK_ERR', 1, 'ro', 1), field('BUS_ACTIVE', 1, 'ro', 2))
    for i in range(8):
        add('i2cs', f'REG{i}', 4*i, 'rw', 0, field('DATA', 8))
    add('i2cs', 'ADDR', 32, 'rw', 66, field('ADDRESS', 7))
    add('i2cs', 'STATUS', 36, 'mixed', 0, field('MASTER_WROTE', 1, 'w1c'),
        field('ADDRESSED', 1, 'ro', 1))
    add('simctl', 'PUTC', 0, 'wo', None, field('CHARACTER', 8, 'wo'))
    add('simctl', 'EXIT', 4, 'wo', None, field('CODE', 32, 'wo'))
    return rows


# Explicit facts, independent of field metadata and generator expressions.
BEHAVIOR = {
    'counters': dict(reset_value=0, high_latch_reset=0, high_before_low=0,
        high_before_low_scope='after_rst_n_reset',
        boot_hold='clear_and_stop_cycle_and_instret', boot_hold_preserves_high_latches=True,
        first_run_clock='cycle_and_successful_retirement_start', lo_read='pre_increment_snapshot',
        high_latch='matching_pre_increment_snapshot_at_closing_edge', halted='cycle_increments_instret_stops'),
    'gpio': dict(input_sync_stages=2, input_sync_reset=0, input_zero_cycles_after_reset=2),
    'reset': dict(chip_reset_sync_stages=2, blocks_receive='already_synchronized_active_low_synchronous_reset',
        boot_hold_sync_stages=2, boot_hold_sync_reset=[1, 1],
        boot_hold_sync_reset_control='synchronized_rst_n', boot_hold_clears_memories=False, boot_hold_clears_peripherals=False,
        execute_after_synchronized_boot_hold_fall_cycles=1),
    'core': dict(legal_instruction_encodings='exact_37_rv32i_encodings_fence_ecall_ebreak',
        fence=dict(opcode=15, funct3=0, other_fields='any_noop'), fence_i='illegal_halt',
        other_misc_mem_funct3='illegal_halt', reserved_funct3_funct7='illegal_halt', other_system_words='illegal_halt',
        halting_clock=dict(cycle_increment=1, instret_increment=0),
        exit_clock=dict(cycle_increment=1, instret_increment=1, end='after_closing_edge')),
    'spim': dict(clkdiv_bits=8, all_clkdiv_values_legal=True, minimum_divider_for_kalam_slave=3,
        tx_when_disabled='ignore_no_busy', rx_valid_clear='rxdata_read_only_not_transfer_start',
        completed_transfer='overwrite_rxdata_no_overrun_flag', duration_clocks='16*(CLKDIV+1)',
        completion='idle_cpol_busy_clear_rxdata_load_rx_valid_set_on_same_edge',
        completion_with_rxdata_read='read_old_byte_store_new_byte_rx_valid_ends_set'),
    'spis': dict(cfg_cpha_bit=0, cfg_cpol_bit=1, cfg_effective='next_chip_select_falling_edge',
        boot_hold_mode=0, boot_hold_preserves_cfg=True, host_write_vs_w1c='host_wrote_ends_set',
        miso_oe_change='third_rising_edge_including_pin_sample', shared_miso_min_deselect_clocks=3,
        input_action='third_rising_edge_including_pin_sample', write_commit='last_sampling_sclk_action_edge',
        miso_clear='chip_select_action_edges', cfg_sample='chip_select_fall_action_edge_including_same_edge_write'),
    'i2cm': dict(presc_bits=12, all_presc_values_legal=True, cmd_when_disabled='ignore', cmd_when_busy='ignore',
        legal_cmd_values=[1,2,4,8,24], other_cmd_combinations='ignore',
        txdata_when_busy='accept_sample_on_write_command_start', ctrl_presc_when_busy='ignore',
        period_clocks='4*(PRESC+1)', command_periods=dict(START=1, STOP=1, WRITE=9, READ=9),
        command_periods_condition='presc_at_least_2_without_stretch',
        quarter_2_start='later_of_presc_plus_1_after_quarter_1_start_and_third_rising_edge_after_scl_high_at_pin',
        ack_error='write_loads_ack_bit_and_start_clears', nack_idle='hold_scl_low_until_next_command',
        busy_set='cmd_write_edge', start_status='clear_ack_error_and_set_bus_active_on_cmd_write_edge',
        stop_status='clear_bus_active_and_busy_on_last_quarter_end',
        write_ack_sample='synchronized_sda_at_ack_quarter_2_start',
        presc_below_15_at_25mhz='legal_register_value_protocol_rate_outside_tested_i2c_spec'),
    'i2cs': dict(register_bits=8, pointer='byte_modulo_8_acknowledged', address_effective='next_start',
        incomplete_byte='discard_on_start_or_stop_before_bit8', external_write_vs_w1c='master_wrote_ends_set',
        input_action='two_flop_synchronizer_plus_edge_flop',
        event_priority=['start', 'stop', 'scl_rise', 'scl_fall'], receive_commit='scl_fall_ending_bit_8',
        addressed_clear='start_or_stop_action_edge',
        transmit_capture='scl_fall_ending_previous_ack_including_same_edge_core_write',
        sda_change='scl_fall_or_release_on_start_stop', address_sample='start_action_edge_including_same_edge_core_write'),
}


def check(data, require):
    require(data['archive_sha256'] == ARCHIVE, 'independent SWIG/Arch-VP archive pin changed')
    sources = data['sources']
    require(len(sources) == len(SOURCES) and
            {s['id']: (s['filename'], s['sha256']) for s in sources} == SOURCES,
            'independent Spec v1.2.1 / companion document pins changed')
    rows = []
    for b in data['banks']:
        for r in b['registers']:
            rows.append((b['name'], r['name'], r['offset'], r['access'], r['reset']['value'],
                tuple((f['name'], f['lsb'], f['width'], f['access']) for f in r['fields'])))
    require(same(rows, expected_registers()), 'independent SPEC register/field/access/reset oracle mismatch')
    require([(b['name'], b['slot'], b['base']) for b in data['banks']] ==
            [(bank, slot, 0x20000000 + 256*slot) for bank, _, _, slot in LAYOUT],
            'independent SPEC bank layout mismatch')
    require(same({k: {n: v for n, v in b.items() if n != 'references'}
             for k, b in data['behavior'].items()}, BEHAVIOR), 'independent SPEC behavior oracle mismatch')
    profile = data['generation']
    expected = [dict(name='soc.'+name, ip=ip, slot=slot) for _, name, ip, slot in LAYOUT]
    expected += [dict(name='soc.'+name, ip=ip, slot=None) for name, ip in
                 [('imem','imem'), ('dmem','dmem'), ('decoder','decoder'), ('cpu0','rv32i')]]
    require(same(profile, dict(schema_version=1, serializer_revision=1, default_instances=expected,
        ip_banks={ip:bank for bank, _, ip, _ in LAYOUT}, global_parameters={
            'soc.imem_bytes':'IMEM_BYTES', 'soc.dmem_bytes':'DMEM_BYTES', 'soc.clock_hz':'clock_hz'})),
        'generation profile changed without source/interface review')
    require(data['open_questions'] == [], 'unexpected register-contract question')
    for bank in data['banks']:
        for reg in bank['registers']:
            b, r = bank['name'], reg['name']
            label = f'{b}.{r}'
            require((reg['read_effect'],reg['write_effect']) == expected_effects(b,r),
                    label+': independent SPEC access-effect mismatch')
            for f in reg['fields']:
                expected_source = ('zero' if f['access']=='wo' else 'computed' if
                    f['name'] in COMPUTED.get((b,r), set()) else 'stored')
                require(f['value_source'] == expected_source, label+': wrong value source')
            expected_read = ('latch_high' if b=='counters' and r.endswith('_LO') else
                             'clear_rx_valid' if (b,r)==('spim','RXDATA') else 'none')
            require(reg['read_effect_id'] == expected_read, label+': wrong read effect')
            require(reg['write_effect_id'] == reg['write_effect'] and reg['write_effect_id'].isidentifier(),
                    label+': wrong write effect annotation')
            require(reg['conditional_read'] is None, label+': unexpected conditional read')
            binding = (dict(parameter='spis_mailbox_words', index=int(r[4:])) if b=='spis' and r.startswith('MBOX')
                       else dict(parameter='i2cs_register_count', index=int(r[3:])) if b=='i2cs' and r.startswith('REG')
                       else None)
            require(reg['array_binding'] == binding, label+': wrong array binding')
    spec_params = [('IMEM_BYTES','spec',1024,[256,512,1024]),
                   ('DMEM_BYTES','spec',256,[256,512,1024,2048,4096]),
                   ('clock_hz','spec',25000000,[25000000])]
    structural = [('gpio_width',8),('spim_chip_selects',2),('spis_mailbox_words',16),('i2cs_register_count',8)]
    behavioral = [('synchronizer_stages',2),('spim_clkdiv_reset',3),('i2cm_presc_reset',62),
                  ('i2cs_address_reset',66),('spis_host_write_wins',True),('i2cs_external_write_wins',True),
                  ('counter_high_half_latch',True),('i2cm_clock_stretch',True),('i2cs_clock_stretch',False)]
    expected_params = spec_params + [(n,'structural',v,None) for n,v in structural] + [
        (n,'behavioral',v,None) for n,v in behavioral]
    require(same([(p['name'],p['parameter_class'],p['default'],p['allowed_values']) for p in data['parameters']],
                 expected_params), 'independent SPEC parameter defaults/domain mismatch')
