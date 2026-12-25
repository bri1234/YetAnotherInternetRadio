"""Build the ESP8266 Arduino IPv4 profile from local sources."""
from pathlib import Path

Import("env")

root = Path(env.subst("$PROJECT_DIR"))
vendor = root / "vendor/lwip2"
sdk = Path(env.PioPlatform().get_package_dir("framework-arduinoespressif8266")) / "tools/sdk"
out = Path(env.subst("$BUILD_DIR")) / "lwip"
out.mkdir(parents=True, exist_ok=True)
if not (out / "user_config.h").exists():
    (out / "user_config.h").touch()

# Match the adapter's Makefile.defs. The SDK side uses the old lwIP ABI.
core = vendor / "upstream/src"
stack = env.Clone(
    CFLAGS=["-std=gnu99"],
    CCFLAGS="-Wall -Wextra -Os -g -free -fipa-pta -Wpointer-arith -fno-inline-functions -nostdlib -mlongcalls -mtext-section-literals -falign-functions=4 -ffunction-sections -fdata-sections -U__STRICT_ANSI__".split(),
    CPPDEFINES="__ets__ ICACHE_FLASH LWIP_OPEN_SRC LWIP_BUILD USE_OPTIMIZE_PRINTF TARGET=arduino ARDUINO=1 TCP_MSS=1460 LWIP_FEATURES=1 LWIP_IPV6=0".split(),
    CPPPATH=list(map(str, [out, root / "lwip", core / "include", vendor / "glue",
                           vendor / "glue-lwip", sdk / "include"])),
)
legacy = stack.Clone(CPPPATH=list(map(str, [out, sdk / "include",
    vendor / "glue-esp/lwip-1.4-arduino/include", vendor / "glue"])))
legacy.Append(CPPDEFINES=["LWIP14GLUE"])
sources = [vendor / "glue/uprint.c"]
sources += [vendor / "glue-lwip" / (name + ".c") for name in
            "lwip-git esp-ping espconn espconn_buf espconn_tcp espconn_udp".split()]
for pattern in ("netif/ethernet.c", "netif/ppp/*.c", "core/*.c", "core/ipv4/*.c",
                "core/ipv6/*.c", "api/*.c", "apps/sntp/*.c", "apps/mdns/*.c"):
    sources.extend(sorted(core.glob(pattern)))
objects = legacy.StaticObject(str(out / "lwip-esp.o"), str(vendor / "glue-esp/lwip-esp.c"))
for src in sources:
    objects.extend(stack.StaticObject(str(out / src.relative_to(vendor).with_suffix(".o")), str(src)))
# This archive name selects flash placement in the ESP8266 linker script.
lib = stack.StaticLibrary(str(out / "lwip_src"), objects)[0]
stock = "lwip2-1460-feat"
if env["LIBS"].count(stock) != 1:
    raise RuntimeError("Expected the ESP8266 Higher Bandwidth IPv4 profile")
env.Replace(LIBS=[lib if item == stock else item for item in env["LIBS"]])
env.Append(LINKFLAGS=["-Wl,-Map," + env.subst("$BUILD_DIR/firmware.map")])
