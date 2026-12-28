# Fixture fonts: provenance and licenses

The fonts of the portable text engine's tests (`src/text_engine/`, track LX6a, docs/decisions/text-engine.md): the `bundled` font
provider serves them, the engine contract suite and the CoreText differential test shape with them. Every font is a Noto family
under the SIL Open Font License 1.1 (redistribution and modification allowed; the license of each family is next to it as
`OFL-<family>.txt`, copied unchanged from the same source directory). None of the modified fonts uses a Reserved Font Name: only
Noto Sans SC's license names one ('Source'), and its family name stays "Noto Sans SC".

Source: `https://github.com/google/fonts`, commit `cc39c4c2c304bc368c9b7c311ea2bcc6013299fe` (2026-11-16), directory `ofl/<family>/`.

| File | Source file | Instance | Code points kept |
| --- | --- | --- | --- |
| `NotoSans-Regular.ttf` | `notosans/NotoSans[wdth,wght].ttf` | wdth 100, wght 400 | 20-7E, A0-17F, 300-36F, 2000-206F, 20AC, 2026, FB00-FB04, 25CC |
| `NotoSans-Bold.ttf` | same | wdth 100, wght 700 | same |
| `NotoNaskhArabic-Regular.ttf` | `notonaskharabic/NotoNaskhArabic[wght].ttf` | wght 400 | 20-40, 600-6FF, 750-77F, 8A0-8FF, FB50-FDFF, FE70-FEFF, 200C-200F, 2066-2069, 25CC |
| `NotoSansHebrew-Regular.ttf` | `notosanshebrew/NotoSansHebrew[wdth,wght].ttf` | wdth 100, wght 400 | 20-40, 590-5FF, FB1D-FB4F, 200C-200F, 25CC |
| `NotoSansDevanagari-Regular.ttf` | `notosansdevanagari/NotoSansDevanagari[wdth,wght].ttf` | wdth 100, wght 400 | 20-40, 900-97F, A8E0-A8FF, 1CD0-1CFF, 200C-200D, 25CC |
| `NotoSansThai-Regular.ttf` | `notosansthai/NotoSansThai[wdth,wght].ttf` | wdth 100, wght 400 | 20-40, E00-E7F, 200B-200D, 25CC |
| `NotoSansSC-Subset.ttf` | `notosanssc/NotoSansSC[wght].ttf` | wght 400 | 20-7E, 3000-303F, 3040-30FF, FF01-FF5E and the 472 distinct ideographs of `NotoSansSC-Subset.chars.txt` |

Downloaded sources (SHA-256):

```
bfb7bb691513f12e734dc346c03a03f784912432d7e3fa8e56efcf906fe86b3d  notosans/NotoSans[wdth,wght].ttf
67b5a525a661b607971fbd3f96a81b89d3a768e74534fca84f18ac97e6fab72f  notonaskharabic/NotoNaskhArabic[wght].ttf
7ef36a2c3593758cdb622e1bdef4f84523e92fbc3ccc667438dd80ff54c2de88  notosanshebrew/NotoSansHebrew[wdth,wght].ttf
14ec4af41f27482216d1c2229f417ff9b1425e1babb014e57d1d40d03229853e  notosansdevanagari/NotoSansDevanagari[wdth,wght].ttf
5a1c559bb539583c8a1fd99d1c5b9491e5e14478c9cd2bd0970d5c3096cc9ef8  notosansthai/NotoSansThai[wdth,wght].ttf
a3041811a78c361b1de50f953c805e0244951c21c5bd412f7232ef0d899af0da  notosanssc/NotoSansSC[wght].ttf
```

Committed fixtures (SHA-256):

```
0ff6440198984826e2de5f236add74070aeea3aeaac92b8dac96e5f9858a11e3  NotoSans-Regular.ttf
cd5eadc1b1b6954a52ed532ac66b35bc537f97e155db13dbe28908735461dda2  NotoSans-Bold.ttf
30723ab9d46fc2f1fca45f5e0f2a609e18361f3cbdbcd87c73f58eab316e154e  NotoNaskhArabic-Regular.ttf
951a17dd775f80a0b8558f93b91e5aaa424db2eca01c33022fbe1a97bb14b497  NotoSansHebrew-Regular.ttf
b9d7301df8b2b057d224e00df4f23f5c1e7a16dab2953e9d01233429185ce510  NotoSansDevanagari-Regular.ttf
ed27361cc6de2179c104ef63daede10ddcc3d0ce5b0803c01847b3da2444f017  NotoSansThai-Regular.ttf
3e5364f683d97844f5f4e74425c6489447c59e71f92964ee9c3385e17983ef94  NotoSansSC-Subset.ttf
```

## How they were made

Static instances and code-point subsets of the variable sources, made with the HarfBuzz subsetter (`hb-subset` 12.2.0, Homebrew),
all OpenType layout features kept, hinting dropped (the engine is unhinted), every name record kept:

    hb-subset <source> --output-file=<file> --variations="<instance>" --layout-features='*' --no-hinting --name-IDs='*' \
      --unicodes=<code points> [--text-file=NotoSansSC-Subset.chars.txt]

## LX6b fixtures (fonts, variable instances, color glyphs)

Every one is under the SIL Open Font License 1.1 (its license next to it, copied unchanged from its source). None uses a Reserved Font
Name (Noto Sans JP's license names 'Source'; its family name stays "Noto Sans JP"). The sbix fixture is derived from the CBDT one and
renamed ("Zrow Test Emoji Sbix"), as the OFL asks of a modified version.

| File | Source | Kept | License |
| --- | --- | --- | --- |
| `NotoSansMono-Regular.ttf` | google/fonts `ofl/notosansmono/NotoSansMono[wdth,wght].ttf`, instance wdth 100, wght 400 | 20-7E | `OFL-notosansmono.txt` |
| `NotoSerif-Regular.ttf` | google/fonts `ofl/notoserif/NotoSerif[wdth,wght].ttf`, instance wdth 100, wght 400 | 20-7E | `OFL-notoserif.txt` |
| `NotoSerif-Italic.ttf` | google/fonts `ofl/notoserif/NotoSerif-Italic[wdth,wght].ttf`, instance wdth 100, wght 400 (the italic face of Noto Serif: the views' fontStyle tests measure it in the Linux guest) | 20-7E | `OFL-notoserif.txt` (the same file as the family's `OFL.txt`) |
| `NotoSansJP-Subset.ttf` | google/fonts `ofl/notosansjp/NotoSansJP[wght].ttf`, instance wght 400 | 20-7E, 5316 | `OFL-notosansjp.txt` |
| `RobotoFlex-Subset.ttf` | google/fonts `ofl/robotoflex/RobotoFlex[GRAD,XOPQ,XTRA,YOPQ,YTAS,YTDE,YTFI,YTLC,YTUC,opsz,slnt,wdth,wght].ttf`, variable: opsz 8..144, wght 100..1000, wdth 25..151 kept, every other axis dropped at its default | 20-7E | `OFL-robotoflex.txt` |
| `BungeeColor-Subset.ttf` | google/fonts `ofl/bungeecolor/BungeeColor-Regular.ttf` (COLRv0) | 41-43 | `OFL-bungeecolor.txt` |
| `NotoColorEmoji-COLRv1-Subset.ttf` | googlefonts/noto-emoji tag `v2.051` (commit `8998f5dd683424a73e2314a8c1f1e359c19e8742`) `fonts/Noto-COLRv1.ttf` | the emoji set below | `OFL-noto-emoji.txt` |
| `NotoColorEmoji-CBDT-Subset.ttf` | googlefonts/noto-emoji tag `v2.051` `fonts/NotoColorEmoji.ttf` (CBDT/CBLC, one strike at 109 ppem) | the emoji set below | `OFL-noto-emoji.txt` |
| `ZrowTestEmoji-Sbix.ttf` | the CBDT subset, its strike moved into an `sbix` table (same PNG bytes, same ppem), renamed | the same | `OFL-noto-emoji.txt` |
| `NotoColorEmoji-SVG-Subset.ttf` | google/fonts `ofl/notocoloremoji/NotoColorEmoji-Regular.ttf` with `COLR` and `CPAL` dropped (an SVG-only face) | 1F600 | `OFL-notocoloremoji.txt` |

The emoji set: `31,263A,2764,FE0E,FE0F,200D,20E3,1F600,1F44B,1F3FD,1F468,1F469,1F467,1F525,1F1E9,1F1EA,1F1EF,1F1F5,1F3F4,E0062,E0065,E0067,E006E,E007F`
(with every ligature of them the source's GSUB forms: the family ZWJ sequences, heart on fire, the flags JP and DE, England's tag
sequence, a skin tone, the keycap 1).

Downloaded sources (SHA-256; google/fonts at the commit above):

```
2cb2adb378a8f574213e23df697050b83c54c27df465a2015552740b2769a081  notosansmono/NotoSansMono[wdth,wght].ttf
4d8e6761424656867019081a1a01336f3cb086982682698714054fc33f782713  notoserif/NotoSerif[wdth,wght].ttf
e87acbc6c0efd0d9a20d6a8cbbda2b266c14be3a3a6f5af8ec9d7b2460570ad1  notoserif/NotoSerif-Italic[wdth,wght].ttf
c2f3b4d463500a2ddcd3849cded1fceeb9fd6d1c32e6cbecd568453ba50fc68f  notosansjp/NotoSansJP[wght].ttf
9b523f7d82593df0107173849ebb8c817471a1df4b4fb2c3cbf40cfd810c8281  robotoflex/RobotoFlex[GRAD,XOPQ,XTRA,YOPQ,YTAS,YTDE,YTFI,YTLC,YTUC,opsz,slnt,wdth,wght].ttf
cf21a786e54f43694f4edbb51a38f81331a4c3414217c524c8cb2d091aa7fd63  bungeecolor/BungeeColor-Regular.ttf
4d82a18d8d95f60ba883ce242bbadbf84a576e987745dd7ba38d71c67cff2d73  notocoloremoji/NotoColorEmoji-Regular.ttf
0ae57fe58645638523ba35f388d93739d292539a9acb84df5700c81b1e1a28d2  noto-emoji v2.051 fonts/Noto-COLRv1.ttf
72a635cb3d2f3524c51620cdde406b217204e8a6a06c6a096ff8ed4b5fd6e27b  noto-emoji v2.051 fonts/NotoColorEmoji.ttf
```

Committed fixtures (SHA-256):

```
f03b2c928c95d15aeeabdf61d786932e34facecd235a64f0b23fd45e06328d87  NotoSansMono-Regular.ttf
6edb53384715150c6538f8a324d559ce9589dba88cfa50bcb1b7835bfcddcc0d  NotoSerif-Regular.ttf
f118d288035637215271de61bd8d53269e9daab13b7246cbc5363c923699a9e0  NotoSerif-Italic.ttf
928e0abcf08e06b4e4c0939da12907f28a3f1d28b42d834161b0ecd22c20c6e1  NotoSansJP-Subset.ttf
c40b9b02d9dd41f73a77b8b0fb4934d3a9ff879199d1d4e590ddb0a6dcc18e15  RobotoFlex-Subset.ttf
e94d20c81cc76237f6e0e3b79dcb980e25bd250ee351469f463af821b0ff6bf3  BungeeColor-Subset.ttf
d7f877c51896c83eedfb3af1065618bae1cbf8053562781c2c8092318c0af5d7  NotoColorEmoji-COLRv1-Subset.ttf
eb54dbc6f66e327505b18168e735bc6ae5d729685f4f076d26f3744da17feb4e  NotoColorEmoji-CBDT-Subset.ttf
c725e003802657329af84b5ed4ea27ceaba45db413655c2b470ee14cdfd1b6fc  ZrowTestEmoji-Sbix.ttf
bac09b817d652a302a8d7a5c71be002088e0059ab30cdd7ea748f684b42d4e60  NotoColorEmoji-SVG-Subset.ttf
```

How they were made (`hb-subset` 12.2.0, Homebrew; fontTools 4.60.1 in a virtual environment, with lxml 6.0.2 for the SVG subset):

    hb-subset <source> --output-file=<file> [--variations="<instance>"] --layout-features='*' --no-hinting --name-IDs='*' --unicodes=<set>
    # Roboto Flex: --variations="GRAD=drop,XOPQ=drop,XTRA=drop,YOPQ=drop,YTAS=drop,YTDE=drop,YTFI=drop,YTLC=drop,YTUC=drop,slnt=drop"
    pyftsubset NotoColorEmoji-Regular.ttf --output-file=NotoColorEmoji-SVG-Subset.ttf --unicodes=1F600 --drop-tables+=COLR,CPAL \
      --name-IDs='*' --no-hinting --layout-features='*'

The sbix fixture (fontTools; the CBDT strike's PNGs unchanged, CBDT small metrics turned into sbix origins):

```python
from fontTools.ttLib import TTFont, newTable
from fontTools.ttLib.tables.sbixStrike import Strike
from fontTools.ttLib.tables.sbixGlyph import Glyph
t = TTFont("NotoColorEmoji-CBDT-Subset.ttf")
cbdt, ppem = t["CBDT"], t["CBLC"].strikes[0].bitmapSizeTable.ppemY
sbix = newTable("sbix"); sbix.version = 1; sbix.flags = 1
strike = Strike(ppem=ppem, resolution=72)
for name in t.getGlyphOrder():
    g = cbdt.strikeData[0].get(name)
    if g is None: strike.glyphs[name] = Glyph(glyphName=name, graphicType=None); continue
    m = g.metrics  # bearingY is the top above the baseline; sbix gives the bottom-left corner
    strike.glyphs[name] = Glyph(glyphName=name, graphicType="png ", originOffsetX=m.BearingX,
                                originOffsetY=m.BearingY - m.height, imageData=g.imageData)
sbix.strikes = {ppem: strike}
del t["CBLC"]; del t["CBDT"]; t["sbix"] = sbix
for rec in t["name"].names:
    if rec.nameID in (1, 4): rec.string = "Zrow Test Emoji Sbix"
    elif rec.nameID == 6: rec.string = "ZrowTestEmojiSbix"
    elif rec.nameID == 3: rec.string = "ZrowTestEmojiSbix-Regular"
t.save("ZrowTestEmoji-Sbix.ttf")
```

`fontconfig/fonts.conf` is the fontconfig provider's test configuration: it sees only this directory, rejects the bitmap, COLRv0 and
SVG fixtures (their tests give them to the engine directly) and maps the generic families and the Han preference per language.

## Upgrading

A new fixture changes this file, its license copy and the tests that name its glyphs in one commit.
