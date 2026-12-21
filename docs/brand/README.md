# BootHush logo and startup assets

[![BootHush](BootHush-banner.png)](BootHush-Scanlines.png)

The official BootHush logo joins a gold **B** and a vermilion **H** in one six-pin chip. The upright wordmark and the chip share a horizontal centerline.

## In a game

Use the [transparent sprite](BootHush-248x32.png) at its native **248 × 32** size. On a 320 × 240 screen, draw its top-left pixel at **(36, 104)**. This leaves equal margins on opposite sides. The sprite fits a 31 × 4 grid of 8 × 8 tiles.

![BootHush centered at 320 by 240](BootHush-320x240.png)

| File | Use |
| --- | --- |
| [Pixel SVG](BootHush-pixel.svg) | Exact outlines of the sprite on the original pixel grid. Scale by whole numbers for crisp edges. |
| [Native PNG](BootHush-320x240.png) | Full 320 × 240 frame with the background included. |
| [Scanline preview](BootHush-Scanlines.png) | The same frame at 1280 × 960 through BootHush’s strong scanline filter. |
| [Startup video](BootHush-Startup.mp4) | A 4.5-second silent fade in and out at 30 fps. |

Keep the source pixels clean and apply [scanlines at display time](../machine-player.md#display-filter). The preview uses four output rows per source row. Applying a second filter to that preview would double the effect.

## In documentation and apps

Use the [full logo on dark backgrounds](BootHush.svg), the [light-background version](BootHush-on-light.svg), or the [standalone chip](BootHush-chip.svg) when space is limited. These SVGs use smooth outlines and require no installed fonts. The [README banner](BootHush-banner.png) shows the center of the scanline preview.

| Color | Native screen value |
| --- | --- |
| Gold B | `#FFBA16` |
| Vermilion H | `#FF501E` |
| Ivory wordmark | `#FFF4DE` |
| Background | `#0E0B12` |

The transparent sprite uses the three logo colors and one transparent palette entry. The native screen replaces transparency with the background color.
