"""Windows release package (RecompLauncher format): a portable ZIP, no installer.

Contents: xibalba.exe, SDL3.dll, recomplauncher.json, README.txt, LICENSE.txt, licenses/.
No game files: the script stops if any packaged file is identical to a file of the game CD.
Usage: py -3 tools/package_windows.py [--draft]   ->  package/output/Xibalba-<version>-windows-x64.zip
--draft builds even if a required license text is missing (never publish a draft)."""
import hashlib, os, re, sys, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
os.chdir(ROOT)
version = re.search(r'#define PIT_VERSION\s+"([^"]+)"', open('src/version.h', encoding='utf-8').read()).group(1)
draft = '--draft' in sys.argv

README = open('package/README.txt.in', encoding='utf-8').read()
for key, value in {'VERSION': version, 'PROGRAM': 'xibalba.exe', 'COMMAND': 'xibalba.exe', 'SAVES': 'recompdata/saves next to xibalba.exe.'}.items():
    README = README.replace(f'@{key}@', value)

files = [
    ('build/Release/xibalba.exe', 'xibalba.exe'),
    ('build/Release/SDL3.dll', 'SDL3.dll'),
    ('package/recomplauncher.json', 'recomplauncher.json'),
    ('LICENSE', 'LICENSE.txt'),
    ('third_party/sdl3/licenses/SDL3/LICENSE.txt', 'licenses/SDL3-zlib.txt'),
    ('package/licenses/OFL-1.1.txt', 'licenses/Liberation-font-OFL-1.1.txt'),
]
missing = [src for src, _ in files if not os.path.exists(src)]
if missing:
    if draft and missing == ['package/licenses/OFL-1.1.txt']:
        print('DRAFT: OFL license text missing - do not publish this zip')
        files = [f for f in files if os.path.exists(f[0])]
    else:
        sys.exit('missing: ' + ', '.join(missing))

# game-file guard: no packaged file may be identical to a file from the game CD
game = set()
for dp, _, fn in os.walk('original/disk'):
    for f in fn: game.add(hashlib.sha256(open(os.path.join(dp, f), 'rb').read()).hexdigest())
for src, _ in files:
    if hashlib.sha256(open(src, 'rb').read()).hexdigest() in game: sys.exit('STOP: game file in package: ' + src)

os.makedirs('package/output', exist_ok=True)
out = f'package/output/Xibalba-{version}-windows-x64{"-DRAFT" if draft else ""}.zip'
with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for src, dst in files: z.write(src, dst)
    z.writestr('README.txt', README.replace('\n', '\r\n'))
data = open(out, 'rb').read()
print(out, len(data), 'bytes, sha256', hashlib.sha256(data).hexdigest())
