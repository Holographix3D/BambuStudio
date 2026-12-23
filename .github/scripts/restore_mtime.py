# Solar3D Fusion: give every tracked file the date of the last commit that changed it,
# so a restored build folder only recompiles files that really changed.
import os, subprocess

files = set(f for f in subprocess.check_output(['git', '-c', 'core.quotepath=off', 'ls-files', '-z']).decode('utf-8', 'replace').split('\0') if f)
dates = {}
p = subprocess.Popen(['git', '-c', 'core.quotepath=off', 'log', '--name-only', '--no-renames', '--format=#%ct', 'HEAD'], stdout=subprocess.PIPE)
t = None
for raw in p.stdout:
    line = raw.decode('utf-8', 'replace').rstrip('\r\n')
    if line.startswith('#'):
        t = int(line[1:])
    elif line and t is not None and line in files and line not in dates:
        dates[line] = t
        if len(dates) == len(files):
            break
p.kill()
done = 0
for f, ts in dates.items():
    try:
        os.utime(f, (ts, ts))
        done += 1
    except OSError:
        pass
print(f'restore_mtime: set dates on {done} of {len(files)} files')
