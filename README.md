# VolumetricCloudsExtended.SA

An enhanced volumetric cloud renderer for **Grand Theft Auto: San Andreas (1.0 US)**.

Procedural, world-space clouds with a continuous 3D cloud deck, distant cloud coverage, and varied high-altitude clouds. Designed to look consistent from the ground and during flight, with an emphasis on performance on older hardware.

![Cloud renderer preview from the ground](docs/previews/ground.jpg)

*Offline renderer preview using a synthetic sky, not an in-game screenshot. See also [above the cloud deck](docs/previews/above-deck.jpg), [high-altitude flight](docs/previews/high-altitude.jpg), [weather comparison](docs/previews/weather-types.jpg), and [lighting comparison](docs/previews/lighting-comparison.jpg).*

## Features

- World-space cloud formations that drift with the game's wind.
- Varied cumulus, rolling cloud banks, rain formations and high wisps, with smooth weather and altitude transitions.
- Detailed nearby clouds and an efficient distant cloud representation.
- Baked skylight, soft self-shadows, and timecycle-aware golden-hour coloration.
- Adjustable cloud coverage, heights, draw distance, and atmospheric haze.
- Optional classic crossed and clustered cloud renderers.
- Preserves the game's native sky, low clouds, fog, and other weather effects.

## Installation

1. Make sure you are using the PC version of GTA San Andreas **1.0 US** with an ASI loader.
2. Download the `VolumetricCloudsExtended.SA-Win32` artifact from [GitHub Actions](https://github.com/Banemanz/VolumetricCloudsExtended.SA/actions/workflows/build.yml).
3. Extract `VolumetricCloudsExtended.asi` and `VolumetricCloudsExtended.cache` into the game directory, or an ASI-loader-supported mod directory. Keep the cache beside the ASI.

The plugin generates `VolumetricCloudsExtended.ini` on first launch. Existing settings are preserved on updates. The included `VolumetricCloudsExtended.defaults.ini` is a reference copy of the default configuration.

## Configuration

Edit the generated INI and restart the game. Every standard setting is explained in the [default INI](VolumetricCloudsExtended.defaults.ini).

| Setting | Default | Description |
| --- | ---: | --- |
| `RenderMode` | 2 | 2: volumetric; 1: clustered classic; 0: crossed classic |
| `HybridClouds` | 1 | 0 selects the lightweight canopy-only mode |
| `TargetProcClouds` | 120 | Amount of cloud coverage; 0 disables custom clouds |
| `MinSpawnZ` / `MaxSpawnZ` | 450 / 800 | Main cloud layer height |
| `UpperCloudDensity` | 0.38 | Scattered clouds above the main deck; 0 disables them |
| `CloudDrawDistance` | 8000 | Cloud visibility distance in world units |
| `CumulusDetail` | 0 | 0: economy; 1: higher detail |
| `FarHalfRes` | 1 | Render eligible distant clouds at reduced resolution |

The defaults are recommended for lower-end hardware.

## Compatibility

This plugin targets GTA San Andreas 1.0 US and Direct3D 9. Other game versions are not supported. If another mod has already replaced the volumetric-cloud call, the plugin leaves it untouched. Compatibility with custom rendering pipelines varies.

If the plugin does not work, check `VolumetricCloudsExtended.log` beside the ASI. Include the log, game version, and relevant graphics mods when reporting an issue.

## Development

Built with C++ and [Plugin-SDK](https://github.com/DK22Pac/plugin-sdk). See [building and testing](docs/DEVELOPMENT.md) for the pinned SDK revision, build instructions, and technical overview.
