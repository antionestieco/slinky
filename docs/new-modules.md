# Adding a new module to openslinky

openslinky is a C++ reconstruction of the Slinky 1.8.9 injected client (one DLL, JNI/JVMTI into Minecraft;
main target = Badlion Client 1.8.9 on Java 17, obfuscated "notch" names, JIds::variant=1 names=0).
The original 66 modules live as data in `src/data/data.s`; new modules are plain C++.

## Pieces

* `include/slinky/newmod.h` - `ModDesc` (descriptor), `ModEvent` (27 event slots), settings structs
  (`NumSetting`, `BoolSetting`, `EnumSetting`, `RangeSetting`) and `ext_class/ext_field/ext_method`
  (lazy lookup of Java members the original ID table lacks, by {obf, MCP, SRG} name).
* `src/engine/jni/extra_modules.cpp` - list of extra descriptors (weak refs; already lists
  `clutch_assist_module`, `void_displace_module`, `speed_mine_module`, `stasis_module`).
* Module file: `src/modules/<cat>/<name>.cpp` - the `ModDesc`, settings, `gui` (W_* calls) and `reg` (R_* calls).
  Look at `src/modules/block/clutch.cpp` (original style, data symbols) for how pages are laid out; new
  modules define settings as C++ globals instead: `NumSetting my_speed = {{}, "Speed", "%.2fx", 0.05f, 0, 1, 3, 1.5f};`
  and pass `&my_speed` to `W_slider(window, gui, &my_speed)` / `R_num(module, "speed", &my_speed)`.
  Note the argument orders: `W_label(gui, window, text)` but `W_slider/W_bool/W_enumw/W_range(window, gui, setting)`.
  Settings are saved under the module name + the R_* key - keep keys stable snake_case.
* Logic file: `src/logic/<cat>/<name>.cpp` - the handlers. Every handler gets `void *event`; the first dword is
  the event type, `+0x08` is usually `Ctx *` (see `struct Hook` / `struct Ctx` in `include/slinky/engine.h`).
  Read the existing handlers for the same slot to learn that event's payload (e.g. `clutch_on_late_tick`,
  `clutch_rotation_override_flag`, `blink_on_packet_sent`, `velocity_packet_hook_watch`,
  `sprint_on_movement_input`, `knockback_displace_on_attack_post`). Toggle events (slot 5) go to every module:
  check that the event's descriptor pointer is yours (see `block_in_enable_remember_facing`).
* The `descriptor.slot[i].priority` orders handlers of one event (higher first; originals use e.g. -100, -1000).

## Java access

* Existing accessors: `src/engine/jni/*.cpp` and `src/engine/base/*.cpp` (`java_get_*`, `java_set_*`, `java_call_*`,
  `get_entity_rotation`, `set_entity_rotation`, packet helpers, raytrace/world helpers, ...). Reuse them - grep first.
  Declare them with `FN(ret, name, (args))` (= extern "C") with EXACTLY the definition's parameter and return
  types: a mismatch here already crashed the client once (a 16-byte struct is passed by address on Win64).
* `include/slinky/jids.h`: every Java class/field/method the engine resolved at start-up (by MCP-ish name).
* Missing members: `ext_class/ext_field/ext_method` with names for all three mappings. Obfuscated 1.8.9 names:
  `tools/mcp-1.8.9/joined.srg` and `external-references/OpenExpo/mappings/{joined.srg,fields.csv,methods.csv}` in
  `C:/Users/pandora/Documents/Pinky-client/Hello/.context/fusion-plus`. A 0 result means "not available": skip the
  feature, never crash.
* All JNI calls go through a null-safe table (`slinky_jni`, `src/engine/jni/jni_safe.cpp`): a null object/ID gives 0.
  Still check pointers you dereference in C, and never keep local refs across ticks (use NewGlobalRef + delete).
* Game-thread only: handlers run on the game thread. Do not allocate Java objects every frame if avoidable.

## Build

```
K="/c/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x64"
export PATH="$K:/c/Users/pandora/slinky_build_tools/bin:/c/Users/pandora/slinky_build_tools:/c/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin:/c/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja:$PATH"
cmake -S . -B build-<you> -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=C:/Users/pandora/slinky_build_tools/toolchain.cmake \
  -DSLINKY_DLLTOOL=C:/Users/pandora/slinky_build_tools/llvm-dlltool.bat -DSLINKY_CLANG=C:/Users/pandora/slinky_build_tools/bin/clang.exe \
  "-DCMAKE_MT=$K/mt.exe" "-DCMAKE_RC_COMPILER=$K/rc.exe"
cmake --build build-<you> -j 6 -- -k 0
```
`build-fix/` is the main build; `build/` is the shipped output folder (do not build into either).
