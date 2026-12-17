# pt/OS design book

**pt** stands for **present tense**. The tagline is **bringing the past into the present**.

## Project names

Use the slash form in logos, titles and headings. Use the joined form in running text, including captions, help text and diagnostics. The lowercase `pt` prefix stays fixed. Capitalize the first letter of the suffix in the joined form and retain acronyms such as `OS`.

| Logo or title | Running text |
| --- | --- |
| pt/OS | ptOS |
| pt/libc | ptLibc |
| pt/Term | ptTerm |

Use the joined form for new brand-derived identifiers and filenames when the surrounding conventions allow it. Follow the language or tool's casing conventions, such as `PTOS_*` macros, `ptos_*` C functions and the GEM filename `PTTERM.PRG`. Spell existing identifiers, filenames, package names, commands and URLs exactly as defined when referring to them.

## Wordmark

<img src="brand/pt-os-master.png" width="320" alt="pt/OS wordmark" />

- Use solid black (`#000000`) on a transparent background. Place the mark on white or another light surface.
- Set the lowercase `pt` higher than the suffix. Move both letters as a unit until the highest point of `p`, including its rounded bowl, lines up with the top edge of `/`. The ascender of `t` extends above both.
- The slash is a solid, forward-leaning parallelogram with parallel sides and flat ends. Its lower edge sits on the suffix baseline. Keep the suffix low and heavy. Preserve the tight optical spacing between `p`, `t`, `/`, and the first suffix letter.
- Use the supplied [pt/OS master](brand/pt-os-master.png) for the OS. Use the same [pt/ prefix](brand/pt-prefix.png) for new `pt/*` wordmarks. Scale the entire mark as one unit and preserve its aspect ratio.

Export the OS wordmark for the websites with ImageMagick.

```sh
magick doc/brand/pt-os-master.png -resize 256x112! -define webp:lossless=true /tmp/pt-os-wordmark.webp
```

## Generate a subproject wordmark

The shared prefix is on a 404 × 336 transparent canvas. In that coordinate system the `p` and `/` tops meet at y = 46, and the low baseline is y = 331. The generator starts the suffix at x = 394, scales the cap height to 232 px, tracks letters at −0.045 em, and adds an 8 px black stroke with rounded joins. It renders **Open Sans ExtraBold** to outlines so the exported SVG needs no installed web font. Use the suffix with its intended capitalization.

With Python 3, FontTools, and an Open Sans ExtraBold TTF installed, run from the repository root. The current exports use Open Sans ExtraBold revision 1.10. The generator expands the canvas for suffix descenders while keeping the prefix and baseline fixed.

```sh
python3 doc/brand/render-wordmark.py Term /tmp/pt-term-wordmark.svg \
  --font /usr/share/fonts/truetype/open-sans/OpenSans-ExtraBold.ttf
python3 doc/brand/render-wordmark.py libc /tmp/pt-libc-wordmark.svg \
  --font /usr/share/fonts/truetype/open-sans/OpenSans-ExtraBold.ttf
```

Compare the export next to the master on white. Check the `p` and slash alignment, the gap after the slash, and the counters at navigation size. Give the image an accessible name matching the project when it supplies the label. Use empty alt text when a surrounding link already names the destination.

## Website palette

Use black text on a white top bar with a 1 px black bottom border. The content area uses TOS desktop green (`#00ff00`). Place reading copy in white panels with a 94% opaque background. Set the transparency on the panel background so the text stays fully opaque.
