#target photoshop
// Opens adjust.psd written by Transbik 2, saves what Photoshop shows: all layers as is, then each adjustment layer alone.
app.preferences.rulerUnits = Units.PIXELS;
var dir = new Folder("D:/ByLaserbik/Transbik2/adj_check/psd");
var log = [];
var oldDialogs = app.displayDialogs;
app.displayDialogs = DialogModes.NO;
function savePng(doc, name) {
    var o = new PNGSaveOptions();
    o.compression = 6;
    o.interlaced = false;
    doc.saveAs(new File(dir.fsName + "/" + name + ".png"), o, true, Extension.LOWERCASE);
}
try {
    var doc = app.open(new File(dir.fsName + "/adjust.psd"));
    log.push("opened: mode=" + doc.mode + " bits=" + doc.bitsPerChannel + " size=" + doc.width + "x" + doc.height + " layers=" + doc.layers.length);
    var adj = [];
    for (var i = doc.layers.length - 1; i >= 0; i--) { // bottom to top
        var l = doc.layers[i];
        var kind = l.typename == "ArtLayer" ? String(l.kind) : "set";
        log.push("layer " + (doc.layers.length - 1 - i) + ": " + kind + " visible=" + l.visible + " opacity=" + Math.round(l.opacity) + " blend=" + l.blendMode + " name=" + l.name);
        if (l.typename == "ArtLayer" && l.kind != LayerKind.NORMAL) adj.push(l);
    }
    savePng(doc, "ps_full");
    log.push("saved ps_full, adjustment layers: " + adj.length);
    for (var a = 0; a < adj.length; a++) adj[a].visible = false;
    for (var b = 0; b < adj.length; b++) {
        adj[b].visible = true;
        savePng(doc, "ps_only_" + b);
        adj[b].visible = false;
        log.push("saved ps_only_" + b);
    }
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
