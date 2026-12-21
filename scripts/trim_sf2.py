#!/usr/bin/env python3
"""Trim a SoundFont2 (.sf2) file to only the presets and percussion keys used by given MIDI files."""
import os
import struct
import sys


def parse_midi_usage(path):
    b = open(path, 'rb').read()
    if len(b) < 14 or b[:4] != b'MThd':
        return None
    hlen = struct.unpack_from('>I', b, 4)[0]
    ntrks = struct.unpack_from('>H', b, 10)[0]
    pos = 8 + hlen
    presets = set()
    perc_keys = set()
    chan_bank_msb = [0] * 16
    chan_bank_lsb = [0] * 16
    chan_prog = [0] * 16
    chan_used = [False] * 16

    for _ in range(ntrks):
        if pos + 8 > len(b) or b[pos:pos + 4] != b'MTrk':
            return None
        tlen = struct.unpack_from('>I', b, pos + 4)[0]
        pos += 8
        end = pos + tlen
        running = 0
        while pos < end:
            while b[pos] & 0x80:
                pos += 1
            pos += 1
            st = b[pos]
            if st < 0x80:
                st = running
            else:
                pos += 1
                if st < 0xF0:
                    running = st
            hi = st & 0xF0
            ch = st & 0x0F
            if hi == 0x90:
                d1, d2 = b[pos], b[pos + 1]
                pos += 2
                if d2 > 0:
                    chan_used[ch] = True
                    if ch == 9:
                        perc_keys.add(d1)
                        presets.add((128, chan_prog[ch]))
                    else:
                        presets.add((chan_bank_msb[ch], chan_prog[ch]))
            elif hi == 0xB0:
                ctrl, val = b[pos], b[pos + 1]
                pos += 2
                if ctrl == 0:
                    chan_bank_msb[ch] = val
                elif ctrl == 32:
                    chan_bank_lsb[ch] = val
            elif hi in (0x80, 0xA0, 0xE0):
                pos += 2
            elif hi == 0xC0:
                chan_prog[ch] = b[pos]
                pos += 1
                if ch == 9:
                    presets.add((128, chan_prog[ch]))
                else:
                    presets.add((chan_bank_msb[ch], chan_prog[ch]))
            elif hi == 0xD0:
                pos += 1
            elif st == 0xFF:
                pos += 1  # meta type
                mlen = 0
                while True:
                    c = b[pos]
                    pos += 1
                    mlen = (mlen << 7) | (c & 0x7F)
                    if not (c & 0x80):
                        break
                pos += mlen
            elif st in (0xF0, 0xF7):
                mlen = 0
                while True:
                    c = b[pos]
                    pos += 1
                    mlen = (mlen << 7) | (c & 0x7F)
                    if not (c & 0x80):
                        break
                pos += mlen
            else:
                return None
    for ch in range(16):
        if chan_used[ch]:
            if ch == 9:
                presets.add((128, chan_prog[ch]))
            else:
                presets.add((chan_bank_msb[ch], chan_prog[ch]))
    return presets, perc_keys


def iter_chunks(buf, start, end):
    p = start
    while p + 8 <= end:
        cid = buf[p:p + 4]
        sz = struct.unpack_from('<I', buf, p + 4)[0]
        yield cid, p + 8, p + 8 + sz
        p += 8 + sz + (sz & 1)


def make_chunk(cid, payload):
    pad = b'\x00' if (len(payload) & 1) else b''
    return cid + struct.pack('<I', len(payload)) + payload + pad


def make_list(ltype, body):
    return make_chunk(b'LIST', ltype + body)


def trim_sf2(sf2_in, sf2_out, wanted_presets, wanted_perc_keys):
    b = open(sf2_in, 'rb').read()
    assert b[:4] == b'RIFF' and b[8:12] == b'sfbk'

    info_chunk = None
    sub = {}
    for cid, s, e in iter_chunks(b, 12, len(b)):
        if cid == b'LIST':
            ltype = b[s:s + 4]
            if ltype == b'INFO':
                info_chunk = b[s - 8:e + ((e - s) & 1)]
            else:
                for scid, ss, se in iter_chunks(b, s + 4, e):
                    sub[scid] = (ss, se)

    def unpack_arr(tag, fmt):
        s, e = sub[tag]
        sz = struct.calcsize(fmt)
        return [struct.unpack_from(fmt, b, p) for p in range(s, e, sz)]

    phdrs = unpack_arr(b'phdr', '<20sHHHIII')
    pbags = unpack_arr(b'pbag', '<HH')
    pmods = unpack_arr(b'pmod', '<HHhHH')
    pgens = unpack_arr(b'pgen', '<HH')
    insts = unpack_arr(b'inst', '<20sH')
    ibags = unpack_arr(b'ibag', '<HH')
    imods = unpack_arr(b'imod', '<HHhHH')
    igens = unpack_arr(b'igen', '<HH')
    shdrs = unpack_arr(b'shdr', '<20sIIIIIBbHH')

    smpl_s, smpl_e = sub[b'smpl']
    smpl_bytes = b[smpl_s:smpl_e]

    # Step 1: pick needed presets (fall back to bank 0 if bank-specific preset absent)
    kept_preset_indices = []
    available = {(p[2], p[1]): i for i, p in enumerate(phdrs[:-1])}
    for bank, preset in sorted(wanted_presets):
        if (bank, preset) in available:
            kept_preset_indices.append(available[(bank, preset)])
        elif bank != 128 and (0, preset) in available:
            kept_preset_indices.append(available[(0, preset)])
    kept_preset_indices = sorted(set(kept_preset_indices))

    # Step 2: collect needed instruments & remember if an instrument is ONLY used by drum presets
    inst_non_drum = set()
    inst_drum = set()
    for pi in kept_preset_indices:
        bank = phdrs[pi][2]
        bag0, bag1 = phdrs[pi][3], phdrs[pi + 1][3]
        for bi in range(bag0, bag1):
            g0, g1 = pbags[bi][0], pbags[bi + 1][0]
            for gi in range(g0, g1):
                if pgens[gi][0] == 41:  # instrument
                    ii = pgens[gi][1]
                    if bank == 128:
                        inst_drum.add(ii)
                    else:
                        inst_non_drum.add(ii)
    kept_inst_indices = sorted(inst_non_drum | inst_drum)
    inst_remap = {old: new for new, old in enumerate(kept_inst_indices)}

    # Step 3: filter instrument zones (for drum-only instruments, keep global zone + matching keyRange)
    kept_ibags_per_inst = {}
    kept_samples = set()
    for ii in kept_inst_indices:
        drum_only = (ii in inst_drum) and (ii not in inst_non_drum)
        bag0, bag1 = insts[ii][1], insts[ii + 1][1]
        zones = []
        for bi in range(bag0, bag1):
            g0, g1 = ibags[bi][0], ibags[bi + 1][0]
            m0, m1 = ibags[bi][1], ibags[bi + 1][1]
            gens = igens[g0:g1]
            has_sample = any(op == 53 for op, _ in gens)
            if not has_sample:
                # Global zone: always keep
                zones.append((bi, gens, imods[m0:m1]))
                continue
            key_lo, key_hi = 0, 127
            sample_id = None
            for op, amt in gens:
                if op == 43:
                    key_lo, key_hi = amt & 0xFF, (amt >> 8) & 0xFF
                elif op == 53:
                    sample_id = amt
            if (not drum_only) or any(key_lo <= k <= key_hi for k in wanted_perc_keys):
                zones.append((bi, gens, imods[m0:m1]))
                kept_samples.add(sample_id)
                # Keep linked stereo sample if present
                stype = shdrs[sample_id][9]
                if stype in (2, 4):
                    kept_samples.add(shdrs[sample_id][8])
        kept_ibags_per_inst[ii] = zones

    kept_sample_indices = sorted(kept_samples)
    sample_remap = {old: new for new, old in enumerate(kept_sample_indices)}

    # Step 4: rebuild smpl and shdr
    new_smpl = bytearray()
    new_shdrs = []
    for si in kept_sample_indices:
        name, start, end, lstart, lend, sr, pitch, corr, link, stype = shdrs[si]
        # Copy sample range plus 46 zero terminator samples per SF2 spec
        raw = smpl_bytes[start * 2:end * 2]
        new_start = len(new_smpl) // 2
        new_smpl.extend(raw)
        new_end = len(new_smpl) // 2
        new_smpl.extend(b'\x00' * (46 * 2))
        new_lstart = lstart - start + new_start
        new_lend = lend - start + new_start
        new_link = sample_remap.get(link, 0) if stype in (2, 4) else 0
        new_shdrs.append((name, new_start, new_end, new_lstart, new_lend, sr, pitch, corr, new_link, stype))
    # Terminal EOS sample header
    new_shdrs.append((b'EOS' + b'\x00' * 17, 0, 0, 0, 0, 0, 0, 0, 0, 0))

    # Step 5: rebuild inst, ibag, imod, igen
    new_insts = []
    new_ibags = []
    new_imods = []
    new_igens = []
    for ii in kept_inst_indices:
        new_insts.append((insts[ii][0], len(new_ibags)))
        for _, gens, mods in kept_ibags_per_inst[ii]:
            new_ibags.append((len(new_igens), len(new_imods)))
            for op, amt in gens:
                if op == 53:
                    amt = sample_remap[amt]
                new_igens.append((op, amt))
            new_imods.extend(mods)
    new_insts.append((b'EOI' + b'\x00' * 17, len(new_ibags)))
    new_ibags.append((len(new_igens), len(new_imods)))
    new_imods.append((0, 0, 0, 0, 0))
    new_igens.append((0, 0))

    # Step 6: rebuild phdr, pbag, pmod, pgen
    new_phdrs = []
    new_pbags = []
    new_pmods = []
    new_pgens = []
    for pi in kept_preset_indices:
        name, preset, bank, bag0, lib, genre, morph = phdrs[pi]
        bag1 = phdrs[pi + 1][3]
        new_phdrs.append((name, preset, bank, len(new_pbags), lib, genre, morph))
        for bi in range(bag0, bag1):
            g0, g1 = pbags[bi][0], pbags[bi + 1][0]
            m0, m1 = pbags[bi][1], pbags[bi + 1][1]
            new_pbags.append((len(new_pgens), len(new_pmods)))
            for op, amt in pgens[g0:g1]:
                if op == 41:
                    amt = inst_remap[amt]
                new_pgens.append((op, amt))
            new_pmods.extend(pmods[m0:m1])
    new_phdrs.append((b'EOP' + b'\x00' * 17, 255, 255, len(new_pbags), 0, 0, 0))
    new_pbags.append((len(new_pgens), len(new_pmods)))
    new_pmods.append((0, 0, 0, 0, 0))
    new_pgens.append((0, 0))

    def pack_arr(fmt, items):
        return b''.join(struct.pack(fmt, *it) for it in items)

    sdta = make_list(b'sdta', make_chunk(b'smpl', bytes(new_smpl)))
    pdta_body = (
        make_chunk(b'phdr', pack_arr('<20sHHHIII', new_phdrs)) +
        make_chunk(b'pbag', pack_arr('<HH', new_pbags)) +
        make_chunk(b'pmod', pack_arr('<HHhHH', new_pmods)) +
        make_chunk(b'pgen', pack_arr('<HH', new_pgens)) +
        make_chunk(b'inst', pack_arr('<20sH', new_insts)) +
        make_chunk(b'ibag', pack_arr('<HH', new_ibags)) +
        make_chunk(b'imod', pack_arr('<HHhHH', new_imods)) +
        make_chunk(b'igen', pack_arr('<HH', new_igens)) +
        make_chunk(b'shdr', pack_arr('<20sIIIIIBbHH', new_shdrs))
    )
    pdta = make_list(b'pdta', pdta_body)
    riff_body = b'sfbk' + info_chunk + sdta + pdta
    out = b'RIFF' + struct.pack('<I', len(riff_body)) + riff_body
    os.makedirs(os.path.dirname(os.path.abspath(sf2_out)), exist_ok=True)
    open(sf2_out, 'wb').write(out)
    print(f"Trimmed {sf2_in} ({len(b):,} B) -> {sf2_out} ({len(out):,} B), {len(kept_preset_indices)} presets, {len(kept_sample_indices)} samples")


def main():
    if len(sys.argv) < 4:
        sys.exit("Usage: trim_sf2.py <input.sf2> <output.sf2> <midi_dir_or_file>...")
    sf2_in, sf2_out = sys.argv[1], sys.argv[2]
    presets, perc_keys = set(), set()
    midi_files = []
    has_mds = False
    for arg in sys.argv[3:]:
        if os.path.isdir(arg):
            for root, _, files in os.walk(arg):
                for fn in files:
                    low = fn.lower()
                    if low.endswith('.mds'):
                        has_mds = True
                    elif low.endswith('.mid') and low != 'pinball2.mid':
                        midi_files.append(os.path.join(root, fn))
        else:
            midi_files.append(arg)
    if has_mds or not midi_files:
        open(sf2_out, 'wb').write(open(sf2_in, 'rb').read())
        print(f"Copied full {sf2_in} -> {sf2_out} (has_mds={has_mds}, midi_files={len(midi_files)})")
        return
    for mf in midi_files:
        res = parse_midi_usage(mf)
        if res is None:
            open(sf2_out, 'wb').write(open(sf2_in, 'rb').read())
            print(f"Fallback full copy due to unparsed {mf}")
            return
        p, pk = res
        presets |= p
        perc_keys |= pk
    trim_sf2(sf2_in, sf2_out, presets, perc_keys)


if __name__ == '__main__':
    main()
