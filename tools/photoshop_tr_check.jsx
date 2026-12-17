#target photoshop
// Samples of layer transforms for comparison with Transbik 2: scale, rotate, skew.
app.preferences.rulerUnits = Units.PIXELS;
var dir = new Folder("D:/ByLaserbik/Transbik2/adj_check/tr");
var outDir = new Folder(dir.fsName + "/out");
if (!outDir.exists) outDir.create();
var log = [];
var oldDialogs = app.displayDialogs;
app.displayDialogs = DialogModes.NO;
function cT(s) { return charIDToTypeID(s); }
function sT(s) { return stringIDToTypeID(s); }
function numTag(v) { return String(v).replace(".", "_").replace("-", "m"); }
// w, h — percent; angle — degrees (Photoshop: clockwise); skewH, skewV — degrees; interp — charID or "" for default
function freeTransform(w, h, angle, skewH, skewV, interp) {
    var d = new ActionDescriptor();
    var r = new ActionReference();
    r.putEnumerated(cT("Lyr "), cT("Ordn"), cT("Trgt"));
    d.putReference(cT("null"), r);
    d.putEnumerated(cT("FTcs"), cT("QCSt"), cT("Qcsa"));
    var o = new ActionDescriptor();
    o.putUnitDouble(cT("Hrzn"), cT("#Pxl"), 0);
    o.putUnitDouble(cT("Vrtc"), cT("#Pxl"), 0);
    d.putObject(cT("Ofst"), cT("Ofst"), o);
    d.putUnitDouble(cT("Wdth"), cT("#Prc"), w);
    d.putUnitDouble(cT("Hght"), cT("#Prc"), h);
    if (skewH != 0 || skewV != 0) {
        var sk = new ActionDescriptor();
        sk.putUnitDouble(cT("Hrzn"), cT("#Ang"), skewH);
        sk.putUnitDouble(cT("Vrtc"), cT("#Ang"), skewV);
        d.putObject(cT("Skew"), cT("Pnt "), sk);
    }
    d.putUnitDouble(cT("Angl"), cT("#Ang"), angle);
    if (interp != "") d.putEnumerated(cT("Intr"), cT("Intp"), cT(interp));
    executeAction(cT("Trnf"), d, DialogModes.NO);
}
function run(file, fn) {
    try {
        var src = app.open(new File(dir.fsName + "/source.png"));
        try {
            fn(src);
            var b = src.activeLayer.bounds;
            var o = new PNGSaveOptions();
            o.compression = 6;
            o.interlaced = false;
            src.saveAs(new File(outDir.fsName + "/" + file + ".png"), o, true, Extension.LOWERCASE);
            log.push("ok " + file + " bounds " + b[0].value + " " + b[1].value + " " + b[2].value + " " + b[3].value);
        } catch (e) {
            log.push("ERROR " + file + ": " + e + " line " + e.line);
        }
        src.close(SaveOptions.DONOTSAVECHANGES);
    } catch (e2) {
        log.push("ERROR open for " + file + ": " + e2);
    }
}
try {
    var i;
    var angles = [5, 17, 30, 45, 90, -17];
    for (i = 0; i < angles.length; i++) {
        (function (a) { run("rot_" + numTag(a), function () { freeTransform(100, 100, a, 0, 0, "Bcbc"); }); })(angles[i]);
    }
    var scales = [[150, 150], [200, 200], [73, 73], [50, 50], [30, 30], [130, 80], [85, 85], [95, 95]];
    for (i = 0; i < scales.length; i++) {
        (function (s) { run("scale_" + s[0] + "_" + s[1], function () { freeTransform(s[0], s[1], 0, 0, 0, "Bcbc"); }); })(scales[i]);
    }
    var skews = [[20, 0], [-15, 0], [0, 20], [0, -15]];
    for (i = 0; i < skews.length; i++) {
        (function (s) { run("skew_" + numTag(s[0]) + "_" + numTag(s[1]), function () { freeTransform(100, 100, 0, s[0], s[1], "Bcbc"); }); })(skews[i]);
    }
    run("mix_120_90_25_10", function () { freeTransform(120, 90, 25, 10, 0, "Bcbc"); });
    run("default_rot_17", function () { freeTransform(100, 100, 17, 0, 0, ""); });
    run("default_scale_73", function () { freeTransform(73, 73, 0, 0, 0, ""); });
    run("default_scale_150", function () { freeTransform(150, 150, 0, 0, 0, ""); });
    run("bilinear_rot_17", function () { freeTransform(100, 100, 17, 0, 0, "Blnr"); });
    run("dom_rot_17", function (doc) { doc.activeLayer.rotate(17, AnchorPosition.MIDDLECENTER); });
    run("dom_scale_73", function (doc) { doc.activeLayer.resize(73, 73, AnchorPosition.MIDDLECENTER); });
    run("none", function () { });
    log.push("interpolation preference: " + app.preferences.interpolation);
} catch (fatal) {
    log.push("FATAL: " + fatal + " line " + fatal.line);
}
log.push("done, photoshop " + app.version);
app.displayDialogs = oldDialogs;
var lf = new File(dir.fsName + "/log.txt");
lf.encoding = "UTF-8";
lf.open("w");
lf.write(log.join("\n"));
lf.close();
