#target photoshop
// Opens fx.psd written by Transbik 2 (layers with effects as groups of plain layers) and saves what Photoshop shows.
app.preferences.rulerUnits = Units.PIXELS;
var dir = new Folder("D:/ByLaserbik/Transbik2/adj_check/fx");
var log = [];
var oldDialogs = app.displayDialogs;
app.displayDialogs = DialogModes.NO;
function walk(set, depth) {
    for (var i = set.layers.length - 1; i >= 0; i--) { // bottom to top
        var l = set.layers[i];
        var pad = "";
        for (var d = 0; d < depth; d++) pad += "  ";
        var extra = l.typename == "ArtLayer" ? (" kind=" + l.kind + " clip=" + l.grouped) : " (group)";
        log.push(pad + l.name + extra + " visible=" + l.visible + " opacity=" + Math.round(l.opacity) + " blend=" + l.blendMode);
        if (l.typename == "LayerSet") walk(l, depth + 1);
    }
}
try {
    var doc = app.open(new File(dir.fsName + "/fx.psd"));
    log.push("opened: mode=" + doc.mode + " bits=" + doc.bitsPerChannel + " size=" + doc.width + "x" + doc.height);
    walk(doc, 0);
    var o = new PNGSaveOptions();
    o.compression = 6;
    o.interlaced = false;
    doc.saveAs(new File(dir.fsName + "/ps_fx.png"), o, true, Extension.LOWERCASE);
    log.push("saved ps_fx");
    doc.close(SaveOptions.DONOTSAVECHANGES);
    log.push("done, photoshop " + app.version);
} catch (e) {
    log.push("ERROR: " + e + " line " + e.line);
}
app.displayDialogs = oldDialogs;
var lf = new File(dir.fsName + "/log.txt");
lf.encoding = "UTF-8";
lf.open("w");
lf.write(log.join("\n"));
lf.close();
