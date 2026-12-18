-- MojoReanimate SFSE plugin
--
-- Build (from this folder; xmake finds MSVC through vswhere):
--   ..\xmake-3.0.6-bin\xmake\xmake.exe config -m releasedbg -y
--   ..\xmake-3.0.6-bin\xmake\xmake.exe build -y
-- The DLL lands in build\windows\x64\releasedbg\MojoReanimate.dll.
-- Copy it to <mod>\SFSE\Plugins\ (e.g. the "[NoDelete] Mojo - Powers" MO2 mod).
--
-- Requires CommonLibSF WITH its lib/commonlib-shared submodule
-- (git clone --recurse-submodules https://github.com/libxse/commonlibsf).

set_xmakever("3.0.0")

-- Git clone with submodules (the zip copy in commonlibsf-main lacks commonlib-shared).
includes("../commonlibsf")

set_project("MojoReanimate")
set_version("1.0.0")
set_arch("x64")
set_languages("c++23")
set_warnings("allextra")
set_encodings("utf-8")

add_rules("mode.debug", "mode.releasedbg")

target("MojoReanimate", function()
    add_rules("commonlibsf.plugin", {
        name = "MojoReanimate",
        author = "Mojo",
        description = "Revives actors without resetting their inventory or generated look"
    })

    add_files("src/**.cpp")
    add_includedirs("src")
end)
