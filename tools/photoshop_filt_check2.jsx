#target photoshop
// Second set of filter samples for Transbik 2: exact blur kernels and sharpen modes.
app.preferences.rulerUnits = Units.PIXELS;
var dir = new Folder("D:/ByLaserbik/Transbik2/adj_check/filt2");
var outDir = new Folder(dir.fsName + "/out");
if (!outDir.exists) outDir.create();
var log = [];
var oldDialogs = app.displayDialogs;
app.displayDialogs = DialogModes.NO;
function cT(s) { return charIDToTypeID(s); }
function sT(s) { return stringIDToTypeID(s); }
function smart(amount, radius, noise, legacy, lens) {
    var d = new ActionDescriptor();
    d.putEnumerated(sT("presetKind"), sT("presetKindType"), sT("presetKindCustom"));
    d.putBoolean(sT("useLegacy"), legacy);
    d.putUnitDouble(cT("Amnt"), cT("#Prc"), amount);
    d.putUnitDouble(cT("Rds "), cT("#Pxl"), radius);
    d.putUnitDouble(sT("noiseReduction"), cT("#Prc"), noise);
    if (lens) d.putEnumerated(cT("blur"), sT("blurType"), sT("lensBlur"));
    else d.putEnumerated(cT("blur"), sT("blurType"), cT("GsnB"));
    executeAction(sT("smartSharpen"), d, DialogModes.NO);
}
function numTag(v) { return String(v).replace(".", "_"); }
function run(source, file, fn) {
    try {
        var src = app.open(new File(dir.fsName + "/" + source));
        try {
            fn(src);
            var o = new PNGSaveOptions();
            o.compression = 6;
            o.interlaced = false;
            src.saveAs(new File(outDir.fsName + "/" + file + ".png"), o, true, Extension.LOWERCASE);
            log.push("ok " + file);
        } catch (e) {
            log.push("ERROR " + file + ": " + e + " line " + e.line);
        }
        src.close(SaveOptions.DONOTSAVECHANGES);
    } catch (e2) {
        log.push("ERROR open " + source + " for " + file + ": " + e2);
    }
}
try {
var radii = [];
for (var i = 1; i <= 30; i++) radii.push(i / 10);
radii = radii.concat([3.5, 4, 4.5, 5, 6, 7, 8, 10, 12, 16, 20, 25, 32, 40, 50, 64, 80, 100, 150, 250]);
for (var j = 0; j < radii.length; j++) {
    (function (r) {
        run("line.png", "blur_" + numTag(r), function (doc) { doc.activeLayer.applyGaussianBlur(r); });
    })(radii[j]);
}
var sharp = [[100, 1], [200, 1], [500, 1], [50, 1], [100, 0.5], [100, 2], [100, 4], [200, 3], [100, 8]];
var sources = ["line", "steps", "opaque"];
for (var s = 0; s < sharp.length; s++) {
    for (var k = 0; k < sources.length; k++) {
        (function (p, source) {
            var tail = "_" + source + "_" + p[0] + "_" + numTag(p[1]);
            run(source + ".png", "new" + tail, function () { smart(p[0], p[1], 0, false, false); });
            run(source + ".png", "old" + tail, function () { smart(p[0], p[1], 0, true, false); });
            run(source + ".png", "lens" + tail, function () { smart(p[0], p[1], 0, false, true); });
            run(source + ".png", "usm" + tail, function (doc) { doc.activeLayer.applyUnSharpMask(p[0], p[1], 0); });
        })(sharp[s], sources[k]);
    }
}
var noise = [10, 50, 100];
for (var n = 0; n < noise.length; n++) {
    (function (v) {
        run("line.png", "new_line_200_2_n" + v, function () { smart(200, 2, v, false, false); });
        run("steps.png", "new_steps_200_2_n" + v, function () { smart(200, 2, v, false, false); });
    })(noise[n]);
}
run("line.png", "none_line", function () { });
run("steps.png", "none_steps", function () { });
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
