#target photoshop
// Samples of adjustments for comparison with Transbik 2: opens source.png, applies one adjustment, saves a PNG; repeats.
app.preferences.rulerUnits = Units.PIXELS;
var dir = new Folder("D:/ByLaserbik/Transbik2/adj_check");
var outDir = new Folder(dir.fsName + "/out");
if (!outDir.exists) outDir.create();
var log = [];
var oldDialogs = app.displayDialogs;
app.displayDialogs = DialogModes.NO;
function cT(s) { return charIDToTypeID(s); }
function sT(s) { return stringIDToTypeID(s); }
function chan(code) { var r = new ActionReference(); r.putEnumerated(cT("Chnl"), cT("Chnl"), cT(code)); return r; }
// levels: list of [channelCode, inBlack, inWhite, gamma, outBlack, outWhite]
function levels(list) {
    var d = new ActionDescriptor();
    d.putEnumerated(sT("presetKind"), sT("presetKindType"), sT("presetKindCustom"));
    var adjs = new ActionList();
    for (var i = 0; i < list.length; i++) {
        var a = new ActionDescriptor();
        a.putReference(cT("Chnl"), chan(list[i][0]));
        var inp = new ActionList(); inp.putInteger(list[i][1]); inp.putInteger(list[i][2]); a.putList(cT("Inpt"), inp);
        a.putDouble(cT("Gmm "), list[i][3]);
        var out = new ActionList(); out.putInteger(list[i][4]); out.putInteger(list[i][5]); a.putList(cT("Otpt"), out);
        adjs.putObject(cT("LvlA"), a);
    }
    d.putList(cT("Adjs"), adjs);
    executeAction(cT("Lvls"), d, DialogModes.NO);
}
// curves: list of [channelCode, [[x,y],...]]
function curves(list) {
    var d = new ActionDescriptor();
    d.putEnumerated(sT("presetKind"), sT("presetKindType"), sT("presetKindCustom"));
    var adjs = new ActionList();
    for (var i = 0; i < list.length; i++) {
        var a = new ActionDescriptor();
        a.putReference(cT("Chnl"), chan(list[i][0]));
        var pts = new ActionList();
        for (var k = 0; k < list[i][1].length; k++) {
            var p = new ActionDescriptor();
            p.putDouble(cT("Hrzn"), list[i][1][k][0]);
            p.putDouble(cT("Vrtc"), list[i][1][k][1]);
            pts.putObject(cT("Pnt "), p);
        }
        a.putList(cT("Crv "), pts);
        adjs.putObject(cT("CrvA"), a);
    }
    d.putList(cT("Adjs"), adjs);
    executeAction(cT("Crvs"), d, DialogModes.NO);
}
function hueSat(h, s, l, colorize) {
    var d = new ActionDescriptor();
    d.putEnumerated(sT("presetKind"), sT("presetKindType"), sT("presetKindCustom"));
    d.putBoolean(cT("Clrz"), colorize);
    var adjs = new ActionList();
    var a = new ActionDescriptor();
    a.putInteger(cT("H   "), h);
    a.putInteger(cT("Strt"), s);
    a.putInteger(cT("Lght"), l);
    adjs.putObject(cT("Hst2"), a);
    d.putList(cT("Adjs"), adjs);
    executeAction(cT("HStr"), d, DialogModes.NO);
}
function balance(sh, md, hl, keep) {
    var d = new ActionDescriptor();
    function three(v) { var l = new ActionList(); l.putInteger(v[0]); l.putInteger(v[1]); l.putInteger(v[2]); return l; }
    d.putList(cT("ShdL"), three(sh));
    d.putList(cT("MdtL"), three(md));
    d.putList(cT("HghL"), three(hl));
    d.putBoolean(cT("PrsL"), keep);
    executeAction(cT("ClrB"), d, DialogModes.NO);
}
function blackWhite(r, y, g, c, b, m) {
    var d = new ActionDescriptor();
    d.putEnumerated(sT("presetKind"), sT("presetKindType"), sT("presetKindCustom"));
    d.putInteger(cT("Rd  "), r);
    d.putInteger(cT("Yllw"), y);
    d.putInteger(cT("Grn "), g);
    d.putInteger(cT("Cyn "), c);
    d.putInteger(cT("Bl  "), b);
    d.putInteger(cT("Mgnt"), m);
    d.putBoolean(sT("useTint"), false);
    executeAction(sT("blackAndWhite"), d, DialogModes.NO);
}
function brightContrast(b, c, legacy) {
    var d = new ActionDescriptor();
    d.putInteger(cT("Brgh"), b);
    d.putInteger(cT("Cntr"), c);
    d.putBoolean(sT("useLegacy"), legacy);
    executeAction(cT("BrgC"), d, DialogModes.NO);
}
var S = [
    ["lv1", function () { levels([["Cmps", 30, 200, 1.2, 0, 255]]); }],
    ["lv2", function () { levels([["Cmps", 0, 255, 1.0, 20, 220]]); }],
    ["lv3", function () { levels([["Cmps", 0, 255, 1.0, 0, 128], ["Rd  ", 0, 128, 1.0, 0, 255]]); }],
    ["lv4", function () { levels([["Cmps", 0, 255, 2.0, 0, 255]]); }],
    ["lv5", function () { levels([["Cmps", 0, 255, 0.5, 0, 255]]); }],
    ["cv1", function () { curves([["Cmps", [[0, 0], [70, 40], [180, 215], [255, 255]]]]); }],
    ["cv2", function () { curves([["Cmps", [[0, 0], [128, 90], [255, 255]]], ["Bl  ", [[0, 0], [128, 200], [255, 255]]]]); }],
    ["cv3", function () { curves([["Cmps", [[40, 10], [200, 240]]]]); }],
    ["cv4", function () { curves([["Cmps", [[0, 0], [30, 250], [60, 250], [255, 255]]]]); }],
    ["hs1", function () { hueSat(60, 0, 0, false); }],
    ["hs2", function () { hueSat(-120, 0, 0, false); }],
    ["hs3", function () { hueSat(0, 50, 0, false); }],
    ["hs4", function () { hueSat(0, -50, 0, false); }],
    ["hs5", function () { hueSat(0, 0, 40, false); }],
    ["hs6", function () { hueSat(0, 0, -40, false); }],
    ["hs7", function () { hueSat(30, 20, 10, false); }],
    ["hs8", function () { hueSat(240, 50, 0, true); }],
    ["hs9", function () { hueSat(0, 100, 0, false); }],
    ["hs10", function () { hueSat(0, -100, 0, false); }],
    ["hs11", function () { hueSat(30, 25, 20, true); }],
    ["cb1", function () { balance([0, 0, 0], [60, 0, 0], [0, 0, 0], true); }],
    ["cb2", function () { balance([-30, 0, 40], [0, 0, 0], [40, 0, -30], true); }],
    ["cb3", function () { balance([0, 0, 0], [60, 0, 0], [0, 0, 0], false); }],
    ["cb4", function () { balance([0, 0, 0], [0, -50, 0], [0, 0, 0], true); }],
    ["cb5", function () { balance([100, 0, 0], [0, 0, 0], [0, 0, 0], false); }],
    ["cb6", function () { balance([0, 0, 0], [0, 0, 0], [100, 0, 0], false); }],
    ["cb7", function () { balance([0, 0, 0], [100, 0, 0], [0, 0, 0], false); }],
    ["bw1", function () { blackWhite(40, 60, 40, 60, 20, 80); }],
    ["bw2", function () { blackWhite(100, 60, 40, 60, 20, 80); }],
    ["bw3", function () { blackWhite(-50, 120, 10, 200, -100, 300); }],
    ["bc1", function () { brightContrast(40, 0, false); }],
    ["bc2", function () { brightContrast(-60, 0, false); }],
    ["bc3", function () { brightContrast(0, 50, false); }],
    ["bc4", function () { brightContrast(0, -30, false); }],
    ["bc5", function () { brightContrast(40, 50, false); }],
    ["bc6", function () { brightContrast(150, 0, false); }],
    ["bc7", function () { brightContrast(0, 100, false); }],
    ["bc8", function () { brightContrast(-150, 0, false); }],
    ["bc9", function () { brightContrast(0, -50, false); }],
    ["bc10", function () { brightContrast(100, 0, false); }],
    ["inv", function () { executeAction(cT("Invr"), undefined, DialogModes.NO); }],
    ["none", function () { }]
];
try {
    var src = app.open(new File(dir.fsName + "/source.png"));
    log.push("opened: mode=" + src.mode + " bits=" + src.bitsPerChannel + " profile=" + src.colorProfileType + " size=" + src.width + "x" + src.height);
    for (var i = 0; i < S.length; i++) {
        var d = src.duplicate(S[i][0], true);
        try {
            S[i][1]();
            var o = new PNGSaveOptions();
            o.compression = 6;
            o.interlaced = false;
            d.saveAs(new File(outDir.fsName + "/" + S[i][0] + ".png"), o, true, Extension.LOWERCASE);
            log.push("ok " + S[i][0]);
        } catch (e) {
            log.push("ERROR " + S[i][0] + ": " + e + " line " + e.line);
        }
        d.close(SaveOptions.DONOTSAVECHANGES);
    }
    src.close(SaveOptions.DONOTSAVECHANGES);
    log.push("done, photoshop " + app.version);
} catch (e2) {
    log.push("ERROR: " + e2 + " line " + e2.line);
}
app.displayDialogs = oldDialogs;
var lf = new File(dir.fsName + "/log.txt");
lf.encoding = "UTF-8";
lf.open("w");
lf.write(log.join("\n"));
lf.close();
