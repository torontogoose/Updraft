"""Release gate: header values the Windows 11 loader accepts (it rejects subsystem >= 6.3 with 0xc000007b)."""
import sys, pefile
ok = True
for path in sys.argv[1:]:
    pe = pefile.PE(path, fast_load=True)
    oh = pe.OPTIONAL_HEADER
    sub = (oh.MajorSubsystemVersion, oh.MinorSubsystemVersion)
    osv = (oh.MajorOperatingSystemVersion, oh.MinorOperatingSystemVersion)
    good = (pe.FILE_HEADER.Machine == 0x8664 and oh.Magic == 0x20b and (5, 2) <= sub <= (6, 2)
            and osv <= (6, 2) and oh.Subsystem == 2 and oh.DllCharacteristics & 0x140 == 0x140)
    print(f"{'OK  ' if good else 'BAD '} {path}: x64={pe.FILE_HEADER.Machine == 0x8664} subsystem={sub} os={osv} gui={oh.Subsystem == 2} aslr+nx={oh.DllCharacteristics & 0x140 == 0x140}")
    ok &= good
sys.exit(0 if ok else 1)
