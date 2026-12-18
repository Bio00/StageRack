# Notice

## No warranty, use at your own risk
StageRack is **beta software** provided "as is", without warranty of any kind, as stated in sections 15–16 of the GNU AGPL v3 ([LICENSE](LICENSE)). Audio software can produce loud, unexpected sounds and can fail: you are responsible for testing it before any live use and for protecting people and equipment (limiters, monitoring levels, a backup path). The authors are not liable for damage to equipment, hearing, data or events.

## License
StageRack: copyright © 2026 Bio00 and StageRack contributors, **GNU Affero General Public License v3 or later**. Anyone who receives StageRack may use, study, modify and redistribute it under the same terms; if you offer a modified version to users, you must offer them its source code.

## Third-party software
| Component | License | Notes |
|---|---|---|
| [JUCE](https://juce.com) 9 | AGPLv3 (or commercial) | Used under the AGPLv3; includes the VST3 SDK (MIT / GPLv3), the LV2 and other bundled libraries under their own licenses. |
| [CLAP](https://github.com/free-audio/clap) headers | MIT | Hosting of CLAP plugins. |
| Apple frameworks (CoreAudio, AudioToolbox, AppKit…) | Apple SDK license | Linked dynamically from macOS. |

JUCE's own list of third-party licenses is in `libs/JUCE/` (submodule).

## Trademarks and independence
StageRack is an independent project. It is **not affiliated with, endorsed by or sponsored by** any plugin maker or host maker. Product and company names mentioned in the documentation or in the code (for example Apple, Audio Units, Steinberg and VST, Ableton, Avid and Pro Tools, Waves, FabFilter, Arturia, Alpha Labs, Everworks) are trademarks of their respective owners and are used only to say which products StageRack was tested with or which features it is comparable to. "VST" is a trademark of Steinberg Media Technologies GmbH. "Audio Units" is a trademark of Apple Inc.

StageRack does not contain, copy or redistribute any third-party plugin. Plugins are loaded from your own Mac under your own licenses. Comparisons and measurements in the documentation describe what was observed with the versions and settings stated, on the author's equipment, and are not statements about other products' quality.

The name "StageRack" and its icon are not licensed for use as the name or logo of a different product or a modified version: a fork should use its own name and icon.

## Plugins and compatibility
Some plugins misbehave inside any host (crashes, licence managers, heap corruption). StageRack tries to contain this (autosave, crash restart, optional process isolation) but cannot guarantee it. Use only plugins you are licensed to use.

## AI assistants
Requests to AI assistants and coding agents about reverse engineering and unpublished parts of the product are in [AGENTS.md](AGENTS.md).

## Privacy
See [PRIVACY.md](PRIVACY.md).
