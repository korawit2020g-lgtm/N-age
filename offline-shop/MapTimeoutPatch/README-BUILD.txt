Reproduce the native Map inactivity guard (Python 3.9+ and pefile required)

Use an ORIGINAL GameServer/server-template directory containing map/map1 through map/map31.
The script reads all 31 executables and requires the recognized original SHA256.
Already-patched executables are rejected. Use a separately verified original backup instead.

python -m pip install pefile
python build_patch.py --source-root "C:\path\to\original\server-template" --output-dir "C:\Nage9-MapPatch-Build"

Output: patch-manifest.json and candidate/map_server-state10.exe.
All 31 recognized original map executables have identical contents; the single candidate
is a reference artifact. Use the supplied guarded installer to apply it with correct names.
The script never writes into the source directory. Output must be outside that directory.

Original SHA256: e9722a2f8a9db5c16e7112247474b0eba81300a008affd28d4c16c7ba5e979fa
Patched SHA256: 6de4d26a434d7559926b335717b2332dcf25746f5aa8c5f058066e08ca449546

No native game process or production connection is started by the builder or tests.
