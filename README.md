# Custom Battle Limit

A lightweight runtime mod for **DRAGON BALL: Sparking! ZERO** that increases the Custom Battle save limit.

The default limit is **250**. An optional configuration file allows any value between **51** and **5000**.

## Features

- Does not modify the game executable on disk.
- Does not directly edit, replace, or convert save files.
- Existing Custom Battles remain unchanged.
- Newly created battles behave like normal Custom Battles, including saving, loading, editing, thumbnails, previews, and menu display.
- The displayed counter updates automatically.
- No Cheat Engine, external injector, or mod loader is required.
- The configuration file is optional.
- Finds the limit automatically at startup, so most game updates should not need a new version of the mod.
- Uses fail-closed behaviour: if the limit cannot be identified with certainty, no patch is applied.

## Installation

Extract the mod files into the folder containing:

```text
SparkingZERO-Win64-Shipping.exe
```

The default Steam location is usually:

```text
C:\Program Files (x86)\Steam\steamapps\common\DRAGON BALL Sparking! ZERO\SparkingZERO\Binaries\Win64\
```

If `xinput1_3.dll` already exists in that folder, **do not overwrite it**. Rename the existing file first, for example:

```text
xinput1_3_backup.dll
```

Then launch the game normally.

## Configuration

`CustomBattleLimit.ini` is optional.

Without it, the mod uses a default limit of **250**.

To use a different value, create or edit `CustomBattleLimit.ini` next to the DLL:

```ini
[CustomBattleLimit]
Limit=500
```

Accepted values range from `51` to `5000`.

Missing or invalid values fall back to `250`.

## Uninstallation

Delete the following files from the folder containing the game executable:

```text
xinput1_3.dll
CustomBattleLimit.ini
CustomBattleLimit.log
```

Only `xinput1_3.dll` is required by the mod.

Existing Custom Battles are not deleted. However, after removing the mod, the original game limit applies again and the game may prevent creating additional battles while the saved total is above that limit.

## Compatibility

The mod does not rely on fixed addresses or offsets. At startup it looks for two independent clues in the game code: the places that compare the number of saved battles with the limit, and the place that sets the original limit. Both must point to the same value.

A game update that reworks Custom Battles may still break the detection. If the clues are missing or ambiguous, the mod does not apply any patch and the game continues using its original limit. The mod also does nothing if the original limit is already equal to or higher than the configured one.

The generated `CustomBattleLimit.log` can be used to confirm whether initialization succeeded. If the check hook was applied, the log also records the first time the game checks the limit.

## Warning

**Back up your save file before using this mod.**

This mod does not directly modify save files, but creating more Custom Battles than the game officially supports may still cause unexpected behaviour, corrupted data, or permanent save damage.

Use this mod entirely at your own risk. The authors and contributors are not responsible for lost missions, corrupted saves, lost progress, crashes, or any other damage resulting from its use.

## Bug Reports

When reporting a problem, please include:

- Your game version
- Your configured limit
- The contents of `CustomBattleLimit.log`
- A clear description of what happened

## Building

The project is intended to be built as a 64-bit Release DLL with Visual Studio 2022 and the MSVC v143 toolset.

The proxy DLL exports the XInput functions required by the game and forwards them to the original Windows XInput library.

## Disclaimer

This is an unofficial fan-made project and is not affiliated with or endorsed by Bandai Namco Entertainment, Spike Chunsoft, Toei Animation, or any other rights holder.

No copyrighted game assets, proprietary game source code, original game binaries, or files extracted from the game are included in this repository.

This project is intended for non-commercial use only. It does not bypass DRM, anti-cheat systems, paid content, or online restrictions, and is not intended for competitive or ranked online play.

## License

This project is licensed under the MIT License. See [LICENSE](LICENSE).
