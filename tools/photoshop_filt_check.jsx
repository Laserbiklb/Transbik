#target photoshop
// Samples of filters for comparison with Transbik 2: Gaussian blur, add noise, smart sharpen.
app.preferences.rulerUnits = Units.PIXELS;
var dir = new Folder("D:/ByLaserbik/Transbik2/adj_check/filt");
var outDir = new Folder(dir.fsName + "/out");
if (!outDir.exists) outDir.create();
var log = [];
var oldDialogs = app.displayDialogs;
app.displayDialogs = DialogModes.NO;
function cT(s) { return charIDToTypeID(s); }
function sT(s) { return stringIDToTypeID(s); }
function smart(amount, radius, noise, kind) {
    var d = new ActionDescriptor();
    d.putEnumerated(sT("presetKind"), sT("presetKindType"), sT("presetKindCustom"));
    d.putBoolean(sT("useLegacy"), false);
    d.putUnitDouble(cT("Amnt"), cT("#Prc"), amount);
    d.putUnitDouble(cT("Rds "), cT("#Pxl"), radius);
    d.putUnitDouble(sT("noiseReduction"), cT("#Prc"), noise);
    d.putEnumerated(cT("blur"), sT("blurType"), cT(kind));
    executeAction(sT("smartSharpen"), d, DialogModes.NO);
}
function run(source, name, fn) {
    try {
        var src = app.open(new File(dir.fsName + "/" + source));
        try {
            fn(src);
            var o = new PNGSaveOptions();
            o.compression = 6;
            o.interlaced = false;
            src.saveAs(new File(outDir.fsName + "/" + name + ".png"), o, true, Extension.LOWERCASE);
            log.push("ok " + name);
        } catch (e) {
            log.push("ERROR " + name + ": " + e + " line " + e.line);
        }
        src.close(SaveOptions.DONOTSAVECHANGES);
    } catch (e2) {
        log.push("ERROR open " + source + " for " + name + ": " + e2);
    }
}
var radii = [0.3, 0.5, 1, 1.5, 2, 3, 5, 8, 12, 25, 50];
for (var i = 0; i < radii.length; i++) {
    (function (r) {
        run("opaque.png", "blur_o_" + String(r).replace(".", "_"), function (doc) { doc.activeLayer.applyGaussianBlur(r); });
    })(radii[i]);
}
var radiiL = [1, 3, 8, 20];
for (var j = 0; j < radiiL.length; j++) {
    (function (r) {
        run("layer.png", "blur_l_" + r, function (doc) { doc.activeLayer.applyGaussianBlur(r); });
    })(radiiL[j]);
}
var amounts = [1, 5, 12.5, 25, 50, 100, 200, 400];
for (var k = 0; k < amounts.length; k++) {
    (function (a) {
        var n = String(a).replace(".", "_");
        run("gray.png", "noise_u_" + n, function (doc) { doc.activeLayer.applyAddNoise(a, NoiseDistribution.UNIFORM, false); });
        run("gray.png", "noise_g_" + n, function (doc) { doc.activeLayer.applyAddNoise(a, NoiseDistribution.GAUSSIAN, false); });
    })(amounts[k]);
}
run("gray.png", "noise_um_25", function (doc) { doc.activeLayer.applyAddNoise(25, NoiseDistribution.UNIFORM, true); });
run("gray.png", "noise_gm_25", function (doc) { doc.activeLayer.applyAddNoise(25, NoiseDistribution.GAUSSIAN, true); });
run("opaque.png", "noise_o_u_20", function (doc) { doc.activeLayer.applyAddNoise(20, NoiseDistribution.UNIFORM, false); });
run("layer.png", "noise_l_u_20", function (doc) { doc.activeLayer.applyAddNoise(20, NoiseDistribution.UNIFORM, false); });
var sharp = [[100, 1, 0], [200, 1, 0], [500, 1, 0], [100, 2, 0], [100, 4, 0], [100, 0.5, 0], [50, 1, 0], [100, 8, 0], [300, 3, 0],
             [100, 1, 10], [100, 1, 50], [100, 1, 100], [200, 2, 25], [200, 2, 100]];
for (var s = 0; s < sharp.length; s++) {
    (function (p) {
        var n = "sharp_" + p[0] + "_" + String(p[1]).replace(".", "_") + "_" + p[2];
        run("opaque.png", n, function () { smart(p[0], p[1], p[2], "GsnB"); });
    })(sharp[s]);
}
run("layer.png", "sharp_l_200_2_0", function () { smart(200, 2, 0, "GsnB"); });
run("opaque.png", "none", function () { });
log.push("done, photoshop " + app.version);
app.displayDialogs = oldDialogs;
var lf = new File(dir.fsName + "/log.txt");
lf.encoding = "UTF-8";
lf.open("w");
lf.write(log.join("\n"));
lf.close();
