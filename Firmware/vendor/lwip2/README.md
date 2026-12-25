# ESP8266 lwIP 2.1.3

The radio uses the source revision identified by the Arduino ESP8266 3.1.2
package in `tools/sdk/lwip2/include/lwip-git-hash.h` as
`STABLE-2_1_3_RELEASE/glue:1.2-65-g06164fb`.

- `upstream/` contains the complete [lwIP release](https://github.com/lwip-tcpip/lwip/tree/6ca936f6b588cee702c638eee75c2436e6cf75de)
  with the Arduino port's patches applied. See [COPYING](upstream/COPYING).
- Source [archive](https://codeload.github.com/lwip-tcpip/lwip/tar.gz/refs/tags/STABLE-2_1_3_RELEASE)
  SHA-256 `6add930f7c0c7a8adbe3fef393ecf47ce32ed8dadd00d23042ff61db05b194ef`.
- After extracting the archive, apply each top-level `builder/patches/*.patch`
  from the pinned framework package in lexical order using `patch -p1`
  in the extracted tree. Exclude patch backup files.
- `glue/`, `glue-esp/` and `glue-lwip/` come from the same package's
  `tools/sdk/lwip2/builder/`. The two generated headers `lwip-err-t.h`
  and `lwip-git-hash.h` in `glue-lwip/` come from `tools/sdk/lwip2/include/`.
  The legacy headers in `glue-esp/` describe the SDK interface.

The [build script](../../lwip/build.py) compiles the Arduino port's source
selection locally. Change the [radio settings](../../lwip/lwipopts.h) and
[pool sizes](../../lwip/lwippools.h) outside this vendor tree.

The radio modifies the SDK adapter in `glue-esp/lwip-esp.c` to use fixed
RX descriptors and TX wrappers. The `radio_packet_alloc` and
`radio_packet_free` bridge in `glue/glue.h` and `glue-lwip/lwip-git.c`
routes other SDK packet storage through lwIP's fixed size classes.
Preserve these changes when refreshing the vendor sources.
