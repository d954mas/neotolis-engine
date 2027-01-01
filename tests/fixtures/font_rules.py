"""Makes the font_rules*.ttf/otf fixtures of tests/unit/test_builder.c. Needs fontTools 4.69.1.

Run from this directory: python font_rules.py. The expected kerning stands next to each rule.
1000 units per em. Glyphs are boxes, but for 'o' and the empty space.
"""

from fontTools.feaLib.builder import addOpenTypeFeaturesFromString
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.t2CharStringPen import T2CharStringPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import newTable
from fontTools.ttLib.tables._g_l_y_f import USE_MY_METRICS
from fontTools.ttLib.tables._k_e_r_n import KernTable_format_0

NAMES = [".notdef", "space", "A", "L", "T", "V", "W", "Y", "o", "period", "hyphen", "emdash", "x", "xgrave", "Ge"]
CMAP = {
    0x20: "space", 0xA0: "space", ord("A"): "A", ord("L"): "L", ord("T"): "T", ord("V"): "V",
    ord("W"): "W", ord("Y"): "Y", ord("o"): "o", ord("."): "period", ord("-"): "hyphen",
    0x2014: "emdash", ord("x"): "x", 0xCC: "xgrave", 0x413: "Ge",
}  # fmt: skip


def box(pen, x0, y0, x1, y1):
    pen.moveTo((x0, y0))
    pen.lineTo((x0, y1))
    pen.lineTo((x1, y1))
    pen.lineTo((x1, y0))
    pen.closePath()


FEATURES = """
lookup Latin {
  # The exceptions come first: AV is 0, AW is -30, only AY keeps the class value -100.
  pos A V 0; pos A W -30; pos T o -10; pos T period -40;
  pos L period -5;  # space, A, L and T make a range in the coverage
  pos space A -15; pos A space -15;  # both spaces share a glyph
  pos [A] [V W Y] -100;
  pos [L T V W Y o] [hyphen] -35;
  subtable;
  pos [A] [o] -50;  # Ao is 0: the class subtable above has every pair of A
} Latin;
lookup Formats useExtension {
  # Value formats 68 and 7, each with a value of the right glyph too. To adds up with Latin to -30.
  pos L <0 0 -70 0 <device NULL> <device NULL> <device 12 1> <device NULL>> Y <0 0 0 0>;
  pos L <0 0 -20 0 <device NULL> <device NULL> <device 12 1> <device NULL>> o <0 0 0 0>;
  pos L <7 9 -55 0> T <3 0 0 0>; pos L <7 9 -25 0> x <3 0 0 0>; pos T <7 9 -20 0> o <3 0 0 0>;
} Formats;
lookup Alternate { pos L V -500; } Alternate;  # not of the kern feature: LV is 0
lookup Turkish { pos L W -500; } Turkish;  # not of the default language: LW is 0
lookup Cyrillic { pos T period -40; pos Ge period -60; pos T o 0; } Cyrillic;  # "T." of latn again must not add up, a 0 leaves To to latn
feature kern {
  script cyrl; lookup Cyrillic;
  script latn; lookup Latin; lookup Formats;
  language TRK exclude_dflt; lookup Turkish;
} kern;
feature ss01 { script latn; lookup Alternate; } ss01;
"""


def kern(apple):
    horizontal, vertical = (0, 0x80) if apple else (1, 0)
    result = newTable("kern")
    result.version = 1.0 if apple else 0
    result.kernTables = []
    # AV is -77: the horizontal lists add up, the vertical one does not count
    for coverage, pairs in (
        (horizontal, {("A", "V"): -70, ("A", "W"): -20, ("space", "A"): -11}),
        (vertical, {("A", "V"): -900}),
        (horizontal, {("A", "V"): -7}),
    ):
        sub = KernTable_format_0(apple)
        sub.coverage, sub.tupleIndex, sub.kernTable = coverage, 0 if apple else None, pairs
        result.kernTables.append(sub)
    return result


def base(ttf):
    fb = FontBuilder(1000, isTTF=ttf)
    fb.setupGlyphOrder(NAMES)
    fb.setupCharacterMap(CMAP)
    metrics = {name: (600, 50) for name in NAMES}
    metrics["space"] = (250, 0)
    metrics["hyphen"] = (300, 50)
    metrics["emdash"] = (420, 90)
    metrics["x"] = (600, 80)  # the outline starts at 50: it moves by 30
    metrics["xgrave"] = (640, 50)  # moves by 30 as x, its last USE_MY_METRICS component; the advance is its own
    metrics["o"] = (600, 60)  # moves by 10
    boxes = {name: (50, 0, 550, 700) for name in NAMES if name not in ("space", "emdash", "xgrave")}
    boxes["hyphen"] = (50, 200, 250, 300)
    if ttf:
        glyphs = {"space": TTGlyphPen(None).glyph()}
        for name, corners in boxes.items():
            pen = TTGlyphPen(None)
            box(pen, *corners)
            glyphs[name] = pen.glyph()
        pen = TTGlyphPen(None)
        pen.moveTo((50, 200))
        pen.qCurveTo((50, 400), (450, 500), (450, 200))  # a control point is the top of the box
        pen.lineTo((250, 0))
        pen.closePath()
        pen.moveTo((200, 200))
        pen.lineTo((285, 200))
        pen.lineTo((200, 250))
        pen.closePath()
        glyphs["o"] = pen.glyph()
        pen = TTGlyphPen(glyphs)
        pen.addComponent("hyphen", (1.5, 0, 0, 1, 15, 0))  # x: 50..250 * 1.5 + 15 = 90..390
        glyphs["emdash"] = pen.glyph()
        pen = TTGlyphPen(glyphs)
        pen.addComponent("hyphen", (1.5, 0, 0, 1, -25, 0))
        pen.addComponent("x", (1, 0, 0, 1, 0, 0))
        glyphs["xgrave"] = pen.glyph()
        for component in glyphs["xgrave"].components:
            component.flags |= USE_MY_METRICS
        fb.setupGlyf(glyphs)
        glyphs["o"].xMax = 400  # some fonts have a box that cuts the outline
        fb.font.recalcBBoxes = False
    else:
        strings = {}
        for name in NAMES:
            pen = T2CharStringPen(metrics[name][0], None)
            if name in boxes:
                box(pen, *boxes[name])
            strings[name] = pen.getCharString()
        fb.setupCFF("FontRules", {}, strings, {})
    fb.setupHorizontalMetrics(metrics)
    fb.setupHorizontalHeader(ascent=800, descent=-200)
    fb.setupNameTable({"familyName": "Font Rules", "styleName": "Regular"})
    fb.setupOS2(sTypoAscender=800, sTypoDescender=-200, usWinAscent=800, usWinDescent=200, yStrikeoutPosition=300, yStrikeoutSize=40)
    fb.setupPost(underlinePosition=-100, underlineThickness=50)
    fb.setupHead(unitsPerEm=1000, created=0, modified=0)
    fb.font.recalcTimestamp = False
    return fb.font


if __name__ == "__main__":
    font = base(ttf=True)
    addOpenTypeFeaturesFromString(font, FEATURES)
    font["kern"] = kern(apple=False)  # read only without a 'kern' feature
    font.save("font_rules.ttf")
    font = base(ttf=True)
    font["kern"] = kern(apple=True)
    font.save("font_rules_apple_kern.ttf")
    base(ttf=False).save("font_rules_cff.otf")
