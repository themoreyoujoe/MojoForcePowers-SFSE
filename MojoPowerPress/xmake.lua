-- MojoPowerPress SFSE plugin
--
-- Build (from this folder; xmake finds MSVC through vswhere):
--   ..\xmake-3.0.6-bin\xmake\xmake.exe config -m releasedbg -y
--   ..\xmake-3.0.6-bin\xmake\xmake.exe build -y
-- The DLL lands in build\windows\x64\releasedbg\MojoPowerPress.dll.
-- Copy it to [NoDelete] Mojo - Powers\SFSE\Plugins\.

set_xmakever("3.0.0")

includes("../commonlibsf")

set_project("MojoPowerPress")
set_version("0.1.0")
set_arch("x64")
set_languages("c++23")
set_warnings("allextra")
set_encodings("utf-8")

add_rules("mode.debug", "mode.releasedbg")

target("MojoPowerPress", function()
    add_rules("commonlibsf.plugin", {
        name = "MojoPowerPress",
        author = "Mojo",
        description = "Casts Starborn powers when the power button is pressed instead of released"
    })

    add_files("src/**.cpp")
    add_includedirs("src")
end)
