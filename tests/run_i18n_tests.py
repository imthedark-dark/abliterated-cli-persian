#!/usr/bin/env python3
"""Reuse the built application objects to avoid compiling ImGui twice on low RAM."""
import pathlib
import shlex
import subprocess
import sys

root = pathlib.Path(__file__).resolve().parents[1]
build = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else root / "build").resolve()
output = pathlib.Path(sys.argv[2] if len(sys.argv) > 2 else build / "i18n-test.ppm").resolve()
native = len(sys.argv) > 3 and sys.argv[3] == "native"
prose = len(sys.argv) > 3 and sys.argv[3] == "prose"
ui = prose or native or (len(sys.argv) > 3 and sys.argv[3] == "ui")
flags = (build / "CMakeFiles/abliterated.dir/flags.make").read_text()
def flag(name):
    return shlex.split(next(line.split("=", 1)[1] for line in flags.splitlines() if line.startswith(name + " =")))
link = shlex.split((build / "CMakeFiles/abliterated.dir/link.txt").read_text())
objects = [str(build / item) for item in link if item.endswith(".o") and
           ((ui and not item.endswith(("/main_linux.cpp.o", "/ui/ui.cpp.o"))) or
            (not ui and ("/backend/imgui/" in item or "/src/i18n_helper.cpp.o" in item)))]
libraries = [item for item in link if item.endswith(".so") or item == "-ldl"]
exe = build / ("prose-i18n-tests" if prose else "native-composer-tests" if native else "ui-i18n-tests" if ui else "i18n-tests")
source = root / "tests" / ("prose_i18n_tests.cpp" if prose else "native_composer_tests.cpp" if native else "ui_i18n_tests.cpp" if ui else "i18n_tests.cpp")
subprocess.run(["c++", "-std=c++17", "-O0", "-g", *flag("CXX_DEFINES"), *flag("CXX_INCLUDES"),
                str(source), *objects, *libraries, "-pthread", "-o", str(exe)], check=True)
if not native:
    subprocess.run([str(exe), str(build / "Vazirmatn-Regular.ttf"), str(output)], check=True, timeout=60)
