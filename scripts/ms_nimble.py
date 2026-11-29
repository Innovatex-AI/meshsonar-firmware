# PlatformIO pre-script: Bluetooth companion link on NimBLE instead of Bluedroid, without patching core/MeshCore.
#  - MeshCore's Bluedroid interface (core/MeshCore/src/helpers/esp32/SerialBLEInterface.cpp) is dropped from the build:
#    the framework's Bluedroid "BLE" library is lib_ignore'd, so it could not compile.
#  - with -D MS_BLE_NIMBLE, src/board/ble_shim goes first on every file's include path, so
#    <helpers/esp32/SerialBLEInterface.h> (included by MeshCore's companion_radio main.cpp) resolves to the shim,
#    which maps SerialBLEInterface to MSBleNimble (src/board/MSBleNimble.*); NimBLE-Arduino's headers are added as well.
import os
Import("env")  # type: ignore

shim = os.path.join(env.subst("$PROJECT_DIR"), "src", "board", "ble_shim")  # type: ignore

def _nimble(env):
    # read at build time: build_flags are not parsed into CPPDEFINES yet when a pre-script runs
    return any(d == "MS_BLE_NIMBLE" or (isinstance(d, (tuple, list)) and d[0] == "MS_BLE_NIMBLE")
               for d in env.get("CPPDEFINES", []))

def _middleware(env, node):
    path = node.srcnode().get_abspath().replace("\\", "/")
    if path.endswith("/helpers/esp32/SerialBLEInterface.cpp"):
        return None
    if path.endswith((".cpp", ".c", ".cc")) and _nimble(env):
        # MeshCore's library build does not see the NimBLE dependency (the library finder does not follow the shim),
        # so NimBLE-Arduino's headers are added here too
        nimble_src = env.subst("$PROJECT_LIBDEPS_DIR/$PIOENV/NimBLE-Arduino/src")
        return env.Object(node, CPPPATH=[shim, nimble_src] + list(env.get("CPPPATH", [])))
    return node

env.AddBuildMiddleware(_middleware)  # type: ignore
