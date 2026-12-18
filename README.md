# MojoForcePowers-SFSE

Source for the two SFSE plugins shipped with **Mojo - Force Powers**, a Starfield mod that replaces the Starborn powers with Force powers.

| Plugin | What it does |
|---|---|
| `MojoPowerPress` | Casts the equipped power when the power button is pressed instead of released, and lets a held button keep a concentration (channelled) power going. Settings in `MojoPowerPress.ini`. |
| `MojoReanimate` | Adds Papyrus natives (script `Mojo_Native`) so Necromancy revives a corpse without the engine re-rolling its face and gear. |

Both plugins only install their hooks on game version **1.16.244**, where their addresses and vtable slots were verified. On any other version they do nothing.

## Building

Requires Visual Studio 2022 (MSVC) and [xmake](https://xmake.io) 3.0+.

1. Clone [CommonLibSF](https://github.com/libxse/commonlibsf) with submodules next to the plugin folders:

   ```
   git clone --recurse-submodules https://github.com/libxse/commonlibsf
   ```

   so the layout is:

   ```
   commonlibsf/
   MojoPowerPress/
   MojoReanimate/
   ```

2. In each plugin folder:

   ```
   xmake config -m releasedbg -y
   xmake build -y
   ```

   The DLL is written to `build/windows/x64/releasedbg/`.

3. Copy the DLL (and `MojoPowerPress.ini`) to `Data/SFSE/Plugins/`.

## License

MIT - see [LICENSE](LICENSE).
