import re, sys
p = sys.argv[1]; s = open(p, encoding='utf-8').read()
s = s.replace('static native void nativeState(int buttons, float lx, float ly, float rx, float ry);', 'static void nativeState(int b, float lx, float ly, float rx, float ry) { Fake.state(b, lx, ly, rx, ry); }')
s = s.replace('static native int nativeGpuState();', 'static int nativeGpuState() { return -1; }')
s = re.sub(r'static native void (\w+)\(([^;]*)\);', r'static void \1(\2) {}', s)
assert ' native ' not in re.sub(r'//.*|/\*.*?\*/', '', s, flags=re.S)
open(p, 'w', encoding='utf-8').write(s)
