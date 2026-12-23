Import("env")
import os

# ZScan version shown in Setup's footer.
env.Append(BUILD_FLAGS=['-DFIRMWARE_VERSION=\\"1.1\\"'])
env.Append(BUILD_FLAGS=['-DSQW_ENV=\\"%s\\"' % env["PIOENV"]])
# No try/catch anywhere; dropping unwind tables saves ~60 KB of flash.
env.Append(BUILD_FLAGS=["-fno-exceptions", "-DCORE_DEBUG_LEVEL=0"])


# ---------------------------------------------------------------------------
# TFT_eSPI 2.5.43 predates the ESP32-C5. For the NM-CYD-C5 build only, copy in
# RockBase IoT's C5 processor port (boards/nm-cyd-c5-tft_espi/) and add the two
# dispatch lines. Taken unchanged from SquachWatch-CYD's extra_script.py.
def patch_tft_espi_for_c5(env):
    import shutil

    proj = env.subst("$PROJECT_DIR")
    src = os.path.join(proj, "boards", "nm-cyd-c5-tft_espi")
    lib = os.path.join(env.subst("$PROJECT_LIBDEPS_DIR"), env["PIOENV"], "TFT_eSPI")

    if not os.path.isdir(lib):
        raise Exception(
            "TFT_eSPI is not installed at %s yet, so the ESP32-C5 processor "
            "port cannot be applied. This script must run AFTER the library "
            "manager." % lib
        )

    for name in ("TFT_eSPI_ESP32_C5.c", "TFT_eSPI_ESP32_C5.h"):
        s = os.path.join(src, name)
        d = os.path.join(lib, "Processors", name)
        if not os.path.isfile(s):
            raise Exception("missing %s -- boards/nm-cyd-c5-tft_espi is incomplete" % s)
        # Copy every build: the library can be reinstalled underneath us, and
        # copying 50 KB is cheaper than the failure mode of not copying it.
        shutil.copyfile(s, d)

    # The two dispatch lines. Anchored on the C3 branch that is immediately
    # above where C5 belongs in both files.
    edits = (
        ("TFT_eSPI.h",
         '  #include "Processors/TFT_eSPI_ESP32_C3.h"\n',
         '#elif defined(CONFIG_IDF_TARGET_ESP32C5)\n'
         '  #include "Processors/TFT_eSPI_ESP32_C5.h"\n'),
        ("TFT_eSPI.cpp",
         '    #include "Processors/TFT_eSPI_ESP32_C3.c" // Tested with SPI (8-bit parallel will probably work too!)\n',
         '  #elif defined(CONFIG_IDF_TARGET_ESP32C5)\n'
         '    #include "Processors/TFT_eSPI_ESP32_C5.c"\n'),
    )
    for fname, anchor, addition in edits:
        path = os.path.join(lib, fname)
        with open(path, "r", encoding="utf-8", errors="surrogateescape") as f:
            text = f.read()
        if "TFT_eSPI_ESP32_C5" in text:
            continue                      # already patched; runs are idempotent
        if text.count(anchor) != 1:
            raise Exception(
                "%s: expected exactly one ESP32-C3 include to anchor the C5 "
                "branch to, found %d. TFT_eSPI has changed shape -- check "
                "whether it now supports the C5 on its own."
                % (fname, text.count(anchor))
            )
        text = text.replace(anchor, anchor + addition)
        with open(path, "w", encoding="utf-8", errors="surrogateescape") as f:
            f.write(text)
        print("TFT_eSPI: added ESP32-C5 branch to %s" % fname)



# The phone page (web/wifimap.html), gzipped into a header the firmware serves
# as it is. Written only when it changed, so it does not force a rebuild.
def pack_page(env):
    import gzip

    proj = env.subst("$PROJECT_DIR")
    with open(os.path.join(proj, "web", "wifimap.html"), "rb") as f:
        gz = gzip.compress(f.read().replace(b"\r\n", b"\n"), 9, mtime=0)
    rows = [", ".join("%d" % b for b in gz[i:i + 24]) for i in range(0, len(gz), 24)]
    text = ("// Made from web/wifimap.html by extra_script.py. Do not edit.\n#pragma once\n"
            "#include <stdint.h>\nstatic const uint8_t ZS_PAGE_GZ[] = {\n%s\n};\n" % ",\n".join(rows))
    out = os.path.join(proj, "include", "zs_page.h")
    if not os.path.isfile(out) or open(out, encoding="utf-8").read() != text:
        with open(out, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)


if env["PIOENV"] == "nm-cyd-c5":
    pack_page(env)
    patch_tft_espi_for_c5(env)
