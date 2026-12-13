#!/usr/bin/env python3
import gzip
import re
import pathlib
import subprocess
import sys
p=pathlib.Path(__file__).with_name('size-boundary-golden.txt.gz')
actual=subprocess.check_output([sys.argv[1]])
if len(sys.argv)>2 and sys.argv[2]=='capture':
    p.write_bytes(gzip.compress(actual,mtime=0))
else:
    expected=gzip.decompress(p.read_bytes())
    # Upstream credentials append the opt-in flag immediately before syncBehavior.
    expected=expected.replace(b'"syncBehavior":'.hex().encode(),
                              b'"syncOnSleep":false,"syncBehavior":'.hex().encode())
    # Keep every log event and its order. Credentials, URLs and the request
    # payload are intentionally absent from the diagnostic messages.
    def redacted(line):
        try:
            raw=bytes.fromhex(line.decode())
        except ValueError:
            return line
        if raw.startswith(b"DBG\tKRS\t"):
            raw=re.sub(rb"Set credentials for user: .*",b"Set credentials",raw)
            raw=re.sub(rb"(Set server URL|Set custom header [0-9]+): .*",rb"\1",raw)
        elif raw.startswith((b"DBG\tKOSync\t", b"ERR\tKOSync\t")):
            raw=re.sub(rb"(Authenticating|Creating account|Getting progress|Updating progress): .* \(heap:",rb"\1 (heap:",raw)
            raw=re.sub(rb"Bad URL: .*",b"Bad URL",raw)
            raw=re.sub(rb"Request body: .*",b"Request body prepared",raw,flags=re.S)
            raw=re.sub(rb"(Got progress: [^%]+%) at .*",rb"\1",raw)
        else:
            return line
        return raw.hex().encode()
    expected=b"\n".join(redacted(line) for line in expected.split(b"\n"))
    if actual!=expected:
        a=actual.splitlines();e=expected.splitlines()
        for i,(x,y) in enumerate(zip(a,e)):
            if x!=y:
                print(f'first difference line {i+1}: values suppressed')
                break
        raise SystemExit(f'golden mismatch ({len(actual)} / {len(expected)} bytes)')
    print(f'Sync golden: {len(actual.splitlines())} lines identical')
