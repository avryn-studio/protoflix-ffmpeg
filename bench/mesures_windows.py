"""mesures.py of the laptop's long bench, for Windows (the tower): samples every second until <stop file>
exists, then writes a summary as JSON to <out>, and every sample to <out>.csv.
- the Nvidia card: power, memory, SM/encoder/decoder use, clocks, PCIe traffic (`nvidia-smi dmon`, whole W);
- the processor: time busy (GetSystemTimes), and the CPU time of the server, its ffmpegs and Defender;
- the processor package's power: Windows gives none without a kernel driver (LibreHardwareMonitor needs
  administrator rights): left out, say so;
- memory: the server's and ffmpegs' working sets and private bytes, the system's available memory;
- the disk: bytes written, all physical disks (PDH, English counter names, whatever the system's language),
  and what the server and its ffmpegs wrote themselves (GetProcessIoCounters);
- the conversion folder's size, every 5 s.
python mesures_windows.py <out.json> <stop file> <conversion folder>"""
import ctypes, ctypes.wintypes as W, json, os, subprocess, sys, threading, time

OUT, STOP, TDIR = sys.argv[1], sys.argv[2], sys.argv[3]
k32, psapi, pdh = ctypes.WinDLL('kernel32', use_last_error=True), ctypes.WinDLL('psapi'), ctypes.WinDLL('pdh')

# --- card: one dmon process for the whole run ---
GPU = {}
GPU_COLS = None


def dmon():
    global GPU_COLS
    p = subprocess.Popen(['nvidia-smi', 'dmon', '-s', 'pucmt', '-d', '1'], stdout=subprocess.PIPE, text=True,
                         creationflags=subprocess.CREATE_NO_WINDOW)
    for l in p.stdout:
        f = l.split()
        if not f:
            continue
        if f[0] == '#':
            if f[1] == 'gpu':
                GPU_COLS = f[1:]
            continue
        if GPU_COLS and f[0] == '0':
            GPU.update({c: (float(v) if v not in ('-', 'N/A') else 0.0) for c, v in zip(GPU_COLS, f)})
            GPU['t'] = time.time()
        if os.path.exists(STOP):
            p.kill()
            return


threading.Thread(target=dmon, daemon=True).start()


# --- processor ---
class FT(ctypes.Structure):
    _fields_ = [('lo', W.DWORD), ('hi', W.DWORD)]


def ft(x):
    return (x.hi << 32 | x.lo) / 1e7


def cpu_times():
    i, k, u = FT(), FT(), FT()
    k32.GetSystemTimes(ctypes.byref(i), ctypes.byref(k), ctypes.byref(u))
    idle, total = ft(i), ft(k) + ft(u)  # kernel time counts idle
    return total - idle, total


# --- processes ---
class PE(ctypes.Structure):
    _fields_ = [('dwSize', W.DWORD), ('cntUsage', W.DWORD), ('th32ProcessID', W.DWORD), ('th32DefaultHeapID', ctypes.c_void_p),
                ('th32ModuleID', W.DWORD), ('cntThreads', W.DWORD), ('th32ParentProcessID', W.DWORD), ('pcPriClassBase', ctypes.c_long),
                ('dwFlags', W.DWORD), ('szExeFile', ctypes.c_wchar * 260)]


class PMC(ctypes.Structure):
    _fields_ = [('cb', W.DWORD), ('PageFaultCount', W.DWORD), ('PeakWorkingSetSize', ctypes.c_size_t), ('WorkingSetSize', ctypes.c_size_t),
                ('QuotaPeakPagedPoolUsage', ctypes.c_size_t), ('QuotaPagedPoolUsage', ctypes.c_size_t), ('QuotaPeakNonPagedPoolUsage', ctypes.c_size_t),
                ('QuotaNonPagedPoolUsage', ctypes.c_size_t), ('PagefileUsage', ctypes.c_size_t), ('PeakPagefileUsage', ctypes.c_size_t),
                ('PrivateUsage', ctypes.c_size_t)]


class IOC(ctypes.Structure):
    _fields_ = [(n, ctypes.c_ulonglong) for n in ('ReadOps', 'WriteOps', 'OtherOps', 'ReadBytes', 'WriteBytes', 'OtherBytes')]


k32.CreateToolhelp32Snapshot.restype = W.HANDLE
k32.OpenProcess.restype = W.HANDLE
WATCH = {'protoflix.exe': 'serveur', 'ffmpeg.exe': 'ffmpeg', 'msmpeng.exe': 'defender'}
SEEN = {}  # pid -> (kind, cpu s, write bytes): the last seen, so ended processes still count


def procs():
    snap = k32.CreateToolhelp32Snapshot(2, 0)
    e = PE()
    e.dwSize = ctypes.sizeof(PE)
    ws, priv, n = 0, 0, 0
    ok = k32.Process32FirstW(snap, ctypes.byref(e))
    while ok:
        kind = WATCH.get(e.szExeFile.lower())
        if kind:
            h = k32.OpenProcess(0x1000 | 0x0010, False, e.th32ProcessID)  # limited query, vm read
            if not h:
                h = k32.OpenProcess(0x1000, False, e.th32ProcessID)
            if h:
                c, x, kt, ut, io, m = FT(), FT(), FT(), FT(), IOC(), PMC()
                m.cb = ctypes.sizeof(PMC)
                cpu = ft(kt) + ft(ut) if k32.GetProcessTimes(h, ctypes.byref(c), ctypes.byref(x), ctypes.byref(kt), ctypes.byref(ut)) else 0
                wb = io.WriteBytes if k32.GetProcessIoCounters(h, ctypes.byref(io)) else 0
                if kind != 'defender' and psapi.GetProcessMemoryInfo(h, ctypes.byref(m), m.cb):
                    ws += m.WorkingSetSize
                    priv += m.PrivateUsage
                n += kind == 'ffmpeg'
                SEEN[(e.th32ProcessID, kind)] = (cpu, wb)
                k32.CloseHandle(h)
        ok = k32.Process32NextW(snap, ctypes.byref(e))
    k32.CloseHandle(snap)
    return ws >> 20, priv >> 20, n


def proc_totals():
    t = {}
    for (_, kind), (cpu, wb) in SEEN.items():
        a = t.setdefault(kind, [0.0, 0])
        a[0] += cpu
        a[1] += wb
    return t


class MS(ctypes.Structure):
    _fields_ = [('dwLength', W.DWORD), ('dwMemoryLoad', W.DWORD)] + [(n, ctypes.c_ulonglong) for n in (
        'ullTotalPhys', 'ullAvailPhys', 'ullTotalPageFile', 'ullAvailPageFile', 'ullTotalVirtual', 'ullAvailVirtual', 'ullAvailExtendedVirtual')]


def mem_available():
    m = MS()
    m.dwLength = ctypes.sizeof(MS)
    k32.GlobalMemoryStatusEx(ctypes.byref(m))
    return m.ullAvailPhys >> 20


# --- disk: PDH, English names ---
class PDHV(ctypes.Structure):
    _fields_ = [('CStatus', W.DWORD), ('pad', W.DWORD), ('doubleValue', ctypes.c_double)]


q, ctr = W.HANDLE(), W.HANDLE()
pdh.PdhOpenQueryW(None, 0, ctypes.byref(q))
pdh.PdhAddEnglishCounterW(q, '\\PhysicalDisk(_Total)\\Disk Write Bytes/sec', 0, ctypes.byref(ctr))
# Defender's own process cannot be opened (protected), but its counter can be read.
mpctr = W.HANDLE()
pdh.PdhAddEnglishCounterW(q, '\\Process(MsMpEng)\\% Processor Time', 0, ctypes.byref(mpctr))
pdh.PdhCollectQueryData(q)


def value(c):
    v = PDHV()
    pdh.PdhGetFormattedCounterValue(c, 0x200 | 0x8000, None, ctypes.byref(v))  # PDH_FMT_DOUBLE | PDH_FMT_NOCAP100
    return v.doubleValue


def disk_rate():
    """Bytes written a second, all disks; Defender's processor use, in % of one thread."""
    pdh.PdhCollectQueryData(q)
    return value(ctr), value(mpctr)


def dir_size(d):
    s = 0
    for root, _, files in os.walk(d):
        for f in files:
            try:
                s += os.path.getsize(os.path.join(root, f))
            except OSError:
                pass
    return s >> 20


t0 = time.time()
(b0, tot0), avail0 = cpu_times(), mem_available()
procs()
p0 = proc_totals()
gpu_j, disk_b, n, defender_s = 0.0, 0.0, 0, 0.0
mx = {k: 0.0 for k in ('pwr', 'fb', 'ws', 'priv', 'ff', 'dir', 'rxpci', 'txpci')}
sm = {k: 0.0 for k in ('sm', 'enc', 'dec', 'ff', 'rxpci', 'txpci', 'pclk')}
avail_min, last_t = avail0, t0
csv = open(OUT + '.csv', 'w', encoding='utf-8')
csv.write('t,pwr_w,fb_mb,sm,enc,dec,pclk,rxpci,txpci,cpu_pct,ws_mb,ffmpeg,dir_mb,disk_mbs\n')
lb, lt, dirmb = b0, tot0, 0
while not os.path.exists(STOP):
    time.sleep(1)
    now = time.time()
    dt, last_t = now - last_t, now
    g = dict(GPU)
    gpu_j += g.get('pwr', 0) * dt
    d, mp = disk_rate()
    disk_b += d * dt
    defender_s += mp / 100 * dt
    ws, priv, ff = procs()
    b, tot = cpu_times()
    cpu_pct, lb, lt = 100 * (b - lb) / max(tot - lt, 1e-9), b, tot
    n += 1
    if n % 5 == 0:
        dirmb = dir_size(TDIR)
    for k, v in (('pwr', g.get('pwr', 0)), ('fb', g.get('fb', 0)), ('ws', ws), ('priv', priv), ('ff', ff), ('dir', dirmb),
                 ('rxpci', g.get('rxpci', 0)), ('txpci', g.get('txpci', 0))):
        mx[k] = max(mx[k], v)
    for k in ('sm', 'enc', 'dec', 'rxpci', 'txpci', 'pclk'):
        sm[k] += g.get(k, 0)
    sm['ff'] += ff
    avail_min = min(avail_min, mem_available())
    csv.write(f"{now - t0:.0f},{g.get('pwr', 0):.0f},{g.get('fb', 0):.0f},{g.get('sm', 0):.0f},{g.get('enc', 0):.0f},{g.get('dec', 0):.0f},"
              f"{g.get('pclk', 0):.0f},{g.get('rxpci', 0):.0f},{g.get('txpci', 0):.0f},{cpu_pct:.1f},{ws},{ff},{dirmb},{d / 1e6:.1f}\n")
    csv.flush()
dur = time.time() - t0
b1, tot1 = cpu_times()
p1 = proc_totals()
dp = {k: [p1[k][0] - p0.get(k, [0, 0])[0], p1[k][1] - p0.get(k, [0, 0])[1]] for k in p1}
N = max(n, 1)
json.dump({
    'durée_s': round(dur), 'carte_énergie_kj': round(gpu_j / 1000, 1), 'carte_puissance_moy_w': round(gpu_j / dur, 1), 'carte_puissance_max_w': mx['pwr'],
    'processeur_puissance': 'non mesurée (aucun compteur sous Windows sans pilote noyau)',
    'processeur_occupé_pct': round(100 * (b1 - b0) / max(tot1 - tot0, 1e-9), 1),
    'cpu_serveur_s': round(dp.get('serveur', [0])[0], 1), 'cpu_ffmpeg_s': round(dp.get('ffmpeg', [0])[0], 1),
    'cpu_defender_s': round(defender_s, 1),
    'carte_mémoire_max_mo': mx['fb'], 'carte_utilisation_moy_pct': round(sm['sm'] / N, 1),
    'encodeur_moy_pct': round(sm['enc'] / N, 1), 'décodeur_moy_pct': round(sm['dec'] / N, 1), 'horloge_moy_mhz': round(sm['pclk'] / N),
    'pcie_rx_moy_mbs': round(sm['rxpci'] / N), 'pcie_tx_moy_mbs': round(sm['txpci'] / N), 'pcie_rx_max_mbs': mx['rxpci'], 'pcie_tx_max_mbs': mx['txpci'],
    'ffmpeg_max': int(mx['ff']), 'ffmpeg_moy': round(sm['ff'] / N, 2),
    'ws_serveur_ffmpeg_max_mo': int(mx['ws']), 'privé_serveur_ffmpeg_max_mo': int(mx['priv']), 'mémoire_système_prise_max_mo': avail0 - avail_min,
    'disque_écrit_go': round(disk_b / 1e9, 2), 'écrit_par_serveur_ffmpeg_go': round((dp.get('serveur', [0, 0])[1] + dp.get('ffmpeg', [0, 0])[1]) / 1e9, 2),
    'dossier_conversions_max_mo': int(mx['dir']),
}, open(OUT, 'w', encoding='utf-8'), ensure_ascii=False, indent=1)
