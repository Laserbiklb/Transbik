#target photoshop
// Anti-aliasing samples for comparison with Transbik 2: makes a document, four text lines, saves a PNG per mode.
app.preferences.rulerUnits = Units.PIXELS;
app.preferences.typeUnits = TypeUnits.PIXELS;
var outDir = new Folder("D:/ByLaserbik/Transbik2/aa_check");
if (!outDir.exists) outDir.create();
var log = [];
var oldDialogs = app.displayDialogs;
app.displayDialogs = DialogModes.NO;
try {
    var doc = app.documents.add(new UnitValue(800, "px"), new UnitValue(400, "px"), 72, "aa_check", NewDocumentMode.RGB, DocumentFill.WHITE);
    var black = new SolidColor();
    black.rgb.red = 0; black.rgb.green = 0; black.rgb.blue = 0;
    var lines = [["ComicSansMS", 48, "\u041f\u0440\u043e\u0432\u0435\u0440\u043a\u0430 \u0410\u0431\u0432\u0433\u0434", 60, 110], ["ComicSansMS", 20, "\u041c\u0435\u043b\u043a\u0438\u0439 \u0442\u0435\u043a\u0441\u0442 \u0434\u043b\u044f \u043f\u0440\u043e\u0432\u0435\u0440\u043a\u0438, 123!", 60, 190], ["Arial-BoldMT", 30, "\u0411\u0410-\u0411\u0410\u0425! \u0416\u0438\u0440\u043d\u044b\u0439 Arial", 60, 270], ["ComicSansMS-Bold", 36, "\u0416\u0438\u0440\u043d\u044b\u0439 Comic: \u042d\u0419!", 60, 350]];
    var items = [];
    for (var i = 0; i < lines.length; i++) {
        var layer = doc.artLayers.add();
        layer.kind = LayerKind.TEXT;
        var t = layer.textItem;
        t.kind = TextType.POINTTEXT;
        t.font = lines[i][0];
        t.size = new UnitValue(lines[i][1], "px");
        t.color = black;
        t.contents = lines[i][2];
        t.position = [new UnitValue(lines[i][3], "px"), new UnitValue(lines[i][4], "px")];
        items.push(t);
        log.push("line " + i + ": font=" + t.font + " size=" + t.size + " pos=" + t.position);
    }
    var modes = [["net", AntiAlias.NONE], ["rezkiy", AntiAlias.SHARP], ["chetkiy", AntiAlias.CRISP], ["zhirniy", AntiAlias.STRONG], ["plavniy", AntiAlias.SMOOTH]];
    for (var m = 0; m < modes.length; m++) {
        for (var k = 0; k < items.length; k++) items[k].antiAliasMethod = modes[m][1];
        var f = new File(outDir.fsName + "/" + modes[m][0] + ".png");
        var o = new PNGSaveOptions();
        o.compression = 6;
        o.interlaced = false;
        doc.saveAs(f, o, true, Extension.LOWERCASE);
        log.push("saved " + f.fsName);
    }
    doc.close(SaveOptions.DONOTSAVECHANGES);
    log.push("ok, photoshop " + app.version);
} catch (e) {
    log.push("ERROR: " + e + " line " + e.line);
}
app.displayDialogs = oldDialogs;
var lf = new File(outDir.fsName + "/log.txt");
lf.encoding = "UTF-8";
lf.open("w");
lf.write(log.join("\n"));
lf.close();
