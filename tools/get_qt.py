"""Скачивает Qt для сборки под Windows (MSVC 2022, 64 бита) прямо из хранилища Qt.
get_qt.py <версия, например 6.11.3> <куда> [--only имя_архива]
Берёт только нужное программе: qtbase, qtdeclarative, qtimageformats, qtshadertools и d3dcompiler.
Каждый архив сверяется по SHA-1 из хранилища. Нужен 7z в PATH."""
import hashlib, os, subprocess, sys, urllib.request
import xml.etree.ElementTree as ET

BASE = "https://download.qt.io/online/qtsdkrepository/windows_x86/desktop"
ARCH = "win64_msvc2022_64"
WANT = {  # пакет -> с чего начинаются имена нужных архивов
    "qt.qt6.{v}.{a}": ["qtbase-", "qtdeclarative-", "d3dcompiler_47-"],
    "qt.qt6.{v}.addons.qtimageformats.{a}": ["qtimageformats-"],
    "qt.qt6.{v}.addons.qtshadertools.{a}": ["qtshadertools-"],
}

def fetch(url, tries=4):
    last = None
    for _ in range(tries):
        try:
            with urllib.request.urlopen(url, timeout=120) as r:  # переадресации на зеркала идут сами
                return r.read()
        except Exception as e:  # сеть моргнула — пробуем ещё
            last = e
    raise SystemExit(f"не скачалось: {url}: {last}")

def main():
    version, dest = sys.argv[1], sys.argv[2]
    only = sys.argv[sys.argv.index("--only") + 1] if "--only" in sys.argv else None
    v = version.replace(".", "")
    repo = f"{BASE}/qt6_{v}/qt6_{v}_msvc2022_64"
    root = ET.fromstring(fetch(f"{repo}/Updates.xml"))
    packages = {p.findtext("Name"): p for p in root.findall("PackageUpdate")}
    qt = os.path.join(dest, version, "msvc2022_64")  # архивы лежат «от корня Qt»: bin, lib, plugins, qml…
    os.makedirs(os.path.join(qt, "bin"), exist_ok=True)
    count = 0
    for pattern, prefixes in WANT.items():
        name = pattern.format(v=v, a=ARCH)
        p = packages.get(name)
        if p is None:
            raise SystemExit(f"в хранилище Qt нет пакета {name}")
        ver = p.findtext("Version")
        archives = [a.strip() for a in (p.findtext("DownloadableArchives") or "").split(",") if a.strip()]
        for prefix in prefixes:
            found = [a for a in archives if a.startswith(prefix)]
            if len(found) != 1:
                raise SystemExit(f"{name}: ожидался один архив {prefix}*, найдено {found}")
            arc = found[0]
            if only and not arc.startswith(only):
                continue
            url = f"{repo}/{name}/{ver}{arc}"
            data = fetch(url)
            want = fetch(url + ".sha1").decode().split()[0].strip().lower()
            got = hashlib.sha1(data).hexdigest()
            if got != want:
                raise SystemExit(f"{arc}: архив повреждён (SHA-1 {got}, ждали {want})")
            tmp = os.path.join(dest, arc)
            with open(tmp, "wb") as f:
                f.write(data)
            out = os.path.join(qt, "bin") if prefix.startswith("d3dcompiler") else qt  # d3dcompiler — одна dll, ей место в bin
            subprocess.run(["7z", "x", "-y", "-bso0", "-bsp0", f"-o{out}", tmp], check=True)
            os.remove(tmp)
            count += 1
            print(f"ok {arc} {len(data) / 1e6:.1f} MB", flush=True)
    if not only and not os.path.exists(os.path.join(qt, "bin", "Qt6Core.dll")):
        raise SystemExit(f"после распаковки нет {qt}\\bin\\Qt6Core.dll")
    print(f"Qt {version}: {count} архивов в {qt}")

main()
