import struct

for label, path in [
    ('BBS', r'J:\psp-recomp\extracted\KingdomHeartsBirthBySleep\decrypted\EBOOT.BIN.dec'),
    ('PW',  r'J:\psp-recomp\extracted\MetalGearSolidPeaceWalker\decrypted\EBOOT.BIN.dec'),
]:
    d = open(path, 'rb').read()
    print('=== %s: %d bytes (%x) ===' % (label, len(d), len(d)))
    print('bytes 0..0x40 :', d[:0x40].hex(' '))
    e_type   = struct.unpack_from('<H', d, 0x10)[0]
    e_machine= struct.unpack_from('<H', d, 0x12)[0]
    e_entry  = struct.unpack_from('<I', d, 0x18)[0]
    e_phoff  = struct.unpack_from('<I', d, 0x1C)[0]
    e_shoff  = struct.unpack_from('<I', d, 0x20)[0]
    e_flags  = struct.unpack_from('<I', d, 0x24)[0]
    e_phes   = struct.unpack_from('<H', d, 0x2A)[0]
    e_phnum  = struct.unpack_from('<H', d, 0x2C)[0]
    e_shes   = struct.unpack_from('<H', d, 0x2E)[0]
    e_shnum  = struct.unpack_from('<H', d, 0x30)[0]
    e_shst   = struct.unpack_from('<H', d, 0x32)[0]
    print('type=%d machine=%d entry=%08X phoff=%x shoff=%x flags=%08X' % (e_type, e_machine, e_entry, e_phoff, e_shoff, e_flags))
    print('phes=%x phnum=%d shes=%x shnum=%d shstrndx=%d' % (e_phes, e_phnum, e_shes, e_shnum, e_shst))
    phoff = e_phoff
    for i in range(e_phnum):
        (p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align) = \
            struct.unpack_from('<IIIIIIII', d, phoff + i * e_phes)
        print('  PHR[%d] type=%08X off=%x vaddr=%08X filesz=%x memsz=%x flags=%x align=%x' %
              (i, p_type, p_offset, p_vaddr, p_filesz, p_memsz, p_flags, p_align))
    # section table
    if e_shoff:
        def sec(i): return struct.unpack_from('<IIIIIIIIII', d, e_shoff + i * e_shes)
        shstrtab_off = 0
        try:
            st = sec(e_shst)
            shstrtab_off, shstrtab_sz = st[4], st[5]
        except Exception:
            shstrtab_sz = 0
        def nm(i):
            st = sec(i)
            idx = st[7]
            end = d.find(b'\x00', shstrtab_off + idx)
            return d[shstrtab_off + idx:end].decode(errors='replace')
        print('  sections:')
        for i in range(e_shnum):
            st = sec(i)
            print('    [%2d] %-16s type=%-4d addr=%08X off=%8x size=%6x idx7=%d' % (i, nm(i), st[1], st[3], st[4], st[5], st[7]))
    print()
