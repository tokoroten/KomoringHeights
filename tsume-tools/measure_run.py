"""Run one tsume-batch command at BELOW_NORMAL and measure the whole process (Windows).
Usage: python measure_run.py <exe> "<tsume-batch ...>" <summary.json>
Records CPU (user+kernel, GetProcessTimes), wall, peak working set and peak commit (GetProcessMemoryInfo, read from
the process handle after exit), and a 1 s sample of the working set / private bytes while it runs."""
import ctypes, ctypes.wintypes as W, json, subprocess, sys, time
import psutil

FL = 0x08000000 | 0x00004000  # CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS
exe, cmd, out = sys.argv[1], sys.argv[2], sys.argv[3]


class PMC(ctypes.Structure):
    _fields_ = [('cb', W.DWORD), ('PageFaultCount', W.DWORD), ('PeakWorkingSetSize', ctypes.c_size_t),
                ('WorkingSetSize', ctypes.c_size_t), ('QuotaPeakPagedPoolUsage', ctypes.c_size_t),
                ('QuotaPagedPoolUsage', ctypes.c_size_t), ('QuotaPeakNonPagedPoolUsage', ctypes.c_size_t),
                ('QuotaNonPagedPoolUsage', ctypes.c_size_t), ('PagefileUsage', ctypes.c_size_t),
                ('PeakPagefileUsage', ctypes.c_size_t), ('PrivateUsage', ctypes.c_size_t)]


def ft(f):
    return ((f.dwHighDateTime << 32) | f.dwLowDateTime) / 1e7


t0 = time.time()
p = subprocess.Popen([exe, cmd, ',', 'quit'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, creationflags=FL)
proc = psutil.Process(p.pid)
samples = []
while p.poll() is None:
    try:
        mi = proc.memory_info()
        samples.append((round(time.time() - t0, 1), mi.wset, mi.private))
    except Exception:
        pass
    time.sleep(1.0)
wall = time.time() - t0
h = W.HANDLE(int(p._handle))
c, e, k, u = W.FILETIME(), W.FILETIME(), W.FILETIME(), W.FILETIME()
ctypes.windll.kernel32.GetProcessTimes(h, ctypes.byref(c), ctypes.byref(e), ctypes.byref(k), ctypes.byref(u))
pmc = PMC(); pmc.cb = ctypes.sizeof(PMC)
ctypes.windll.psapi.GetProcessMemoryInfo(h, ctypes.byref(pmc), pmc.cb)
res = {'cmd': cmd, 'exit': p.returncode, 'wall': round(wall, 1), 'cpuUser': round(ft(u), 1), 'cpuKernel': round(ft(k), 1),
       'peakWorkingSetMB': round(pmc.PeakWorkingSetSize / 2**20), 'peakCommitMB': round(pmc.PeakPagefileUsage / 2**20),
       'pageFaults': pmc.PageFaultCount,
       'samples': samples[::max(1, len(samples) // 50)]}
json.dump(res, open(out, 'w'), indent=1)
print(json.dumps({k: v for k, v in res.items() if k != 'samples'}))
