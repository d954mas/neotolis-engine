"""Makes the font_rules*.ttf/otf fixtures of tests/unit/test_builder.c. Needs fontTools.

Run from this directory: python font_rules.py. The expected kerning stands next to each rule.
Every glyph is a box, 1000 units per em.
"""

from fontTools.fontBuilder import FontBuilder
from fontTools.otlLib import builder as otl
from fontTools.pens.t2CharStringPen import T2CharStringPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import newTable
from fontTools.ttLib.tables import otTables as ot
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


def adv(value, **extra):
    return otl.buildValue({"XAdvance": value, **extra})


def lookup(builders, flag=0):
    return otl.buildLookup(builders, flags=flag)


def pairs(glyph_map, table, second=None):
    return otl.buildPairPosGlyphs({pair: (value, second) for pair, value in table.items()}, glyph_map)


def extension(inner):
    """The same lookup through Extension subtables, as large fonts store it."""
    subtables = []
    for table in inner.SubTable:
        ext = ot.ExtensionPos()
        ext.Format, ext.ExtensionLookupType, ext.ExtSubTable = 1, inner.LookupType, table
        subtables.append(ext)
    inner.LookupType, inner.SubTable = 9, subtables
    return inner


def classes(glyph_map, lefts, table):
    return otl.buildPairPosClassesSubtable({(lefts, rights): (value, None) for rights, value in table.items()}, glyph_map)


def gpos(font):
    gm = font.getReverseGlyphMap()
    device = otl.buildDevice({12: 1})
    lookups = [
        # 0, latn. The exceptions come first: AV is 0, AW is -30, only AY keeps the class value -100.
        lookup(
            pairs(gm, {("A", "V"): adv(0), ("A", "W"): adv(-30), ("T", "o"): adv(-10), ("T", "period"): adv(-40)})
            + pairs(gm, {("space", "A"): adv(-15), ("A", "space"): adv(-15)})  # both spaces share a glyph
            + [classes(gm, ("A",), {("V", "W", "Y"): adv(-100)})]
        ),
        # 1, latn. Value formats 68 and 5, the latter with a value of the right glyph too. To adds up with
        # lookup 0 to -30.
        extension(
            lookup(
                pairs(gm, {("L", "Y"): adv(-70, XAdvDevice=device)})
                + pairs(
                    gm,
                    {("L", "T"): adv(-55, XPlacement=7), ("L", "x"): adv(-25, XPlacement=7), ("T", "o"): adv(-20, XPlacement=7)},
                    second=otl.buildValue({"XPlacement": 3}),
                )
            )
        ),
        lookup(pairs(gm, {("L", "V"): adv(-500)})),  # 2, feature ss01 only: LV is 0
        lookup(pairs(gm, {("L", "W"): adv(-500)})),  # 3, kern of Turkish only: LW is 0
        # 4, cyrl. Repeats "T." of latn, which must not add up.
        lookup(pairs(gm, {("T", "period"): adv(-40), ("Ge", "period"): adv(-60)})),
    ]
    # A lookup named twice, as in Inter, is applied once.
    features = [("kern", [4]), ("kern", [0, 1, 0, 1]), ("kern", [3]), ("ss01", [2])]
    scripts = {"cyrl": ([0], {}), "latn": ([1, 3], {"TRK ": [2]})}

    def lang_sys(indices):
        ls = ot.LangSys()
        ls.LookupOrder, ls.ReqFeatureIndex = None, 0xFFFF
        ls.FeatureIndex, ls.FeatureCount = indices, len(indices)
        return ls

    table = ot.GPOS()
    table.Version = 0x00010000
    table.LookupList = ot.LookupList()
    table.LookupList.Lookup = lookups
    table.FeatureList = ot.FeatureList()
    table.FeatureList.FeatureRecord = []
    for tag, indices in features:
        record = ot.FeatureRecord()
        record.FeatureTag, record.Feature = tag, ot.Feature()
        record.Feature.FeatureParams = None
        record.Feature.LookupListIndex, record.Feature.LookupCount = indices, len(indices)
        table.FeatureList.FeatureRecord.append(record)
    table.ScriptList = ot.ScriptList()
    table.ScriptList.ScriptRecord = []
    for tag, (default, languages) in scripts.items():
        record = ot.ScriptRecord()
        record.ScriptTag, record.Script = tag, ot.Script()
        record.Script.DefaultLangSys = lang_sys(default)
        record.Script.LangSysRecord = []
        for lang, indices in languages.items():
            lr = ot.LangSysRecord()
            lr.LangSysTag, lr.LangSys = lang, lang_sys(indices)
            record.Script.LangSysRecord.append(lr)
        table.ScriptList.ScriptRecord.append(record)
    result = newTable("GPOS")
    result.table = table
    return result


def kern(apple):
    sub = KernTable_format_0(apple)
    sub.coverage, sub.tupleIndex = (0, 0) if apple else (1, None)
    sub.kernTable = {("A", "V"): -77, ("space", "A"): -11}
    result = newTable("kern")
    result.version = 1.0 if apple else 0
    result.kernTables = [sub]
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
    metrics["xgrave"] = (600, 50)  # takes the metrics of x, so it moves by 30 too
    boxes = {name: (50, 0, 550, 700) for name in NAMES if name not in ("space", "emdash", "xgrave")}
    boxes["hyphen"] = (50, 200, 250, 300)
    if ttf:
        glyphs = {"space": TTGlyphPen(None).glyph()}
        for name, corners in boxes.items():
            pen = TTGlyphPen(None)
            box(pen, *corners)
            glyphs[name] = pen.glyph()
        pen = TTGlyphPen(glyphs)
        pen.addComponent("hyphen", (1.5, 0, 0, 1, 15, 0))  # x: 50..250 * 1.5 + 15 = 90..390
        glyphs["emdash"] = pen.glyph()
        pen = TTGlyphPen(glyphs)
        pen.addComponent("x", (1, 0, 0, 1, 0, 0))
        glyphs["xgrave"] = pen.glyph()
        glyphs["xgrave"].components[0].flags |= USE_MY_METRICS
        fb.setupGlyf(glyphs)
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
    fb.setupOS2(sTypoAscender=800, sTypoDescender=-200, usWinAscent=800, usWinDescent=200)
    fb.setupPost()
    fb.setupHead(unitsPerEm=1000, created=0, modified=0)
    fb.font.recalcTimestamp = False
    return fb.font


if __name__ == "__main__":
    font = base(ttf=True)
    font["GPOS"] = gpos(font)
    font["kern"] = kern(apple=False)  # read only without a 'kern' feature
    font.save("font_rules.ttf")
    font = base(ttf=True)
    font["kern"] = kern(apple=True)
    font.save("font_rules_apple_kern.ttf")
    base(ttf=False).save("font_rules_cff.otf")
