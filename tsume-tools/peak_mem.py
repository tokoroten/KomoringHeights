"""Run a tsume-batch command at BELOW_NORMAL and report peak working set. Usage: peak_mem.py <exe> "<command>" """
import subprocess, sys, time
import psutil
FL = 0x08000000 | 0x00004000
p = subprocess.Popen([sys.argv[1], sys.argv[2], ',', 'quit'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                     creationflags=FL)
proc = psutil.Process(p.pid)
peak = 0
t0 = time.time()
while p.poll() is None:
    try:
        peak = max(peak, proc.memory_info().peak_wset)
    except Exception:
        pass
    time.sleep(0.2)
print(f'peak working set {peak / 2**20:.0f} MB, wall {time.time() - t0:.1f} s')
