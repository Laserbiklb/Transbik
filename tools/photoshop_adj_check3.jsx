#target photoshop
// Samples of adjustments for comparison with Transbik 2: opens source.png, applies one adjustment, saves a PNG; repeats.
app.preferences.rulerUnits = Units.PIXELS;
var dir = new Folder("D:/ByLaserbik/Transbik2/adj_check");
var outDir = new Folder(dir.fsName + "/out3");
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
    ["p5", function () { brightContrast(5, 0, false); }],
    ["p10", function () { brightContrast(10, 0, false); }],
    ["p15", function () { brightContrast(15, 0, false); }],
    ["p20", function () { brightContrast(20, 0, false); }],
    ["p30", function () { brightContrast(30, 0, false); }],
    ["p60", function () { brightContrast(60, 0, false); }],
    ["p90", function () { brightContrast(90, 0, false); }],
    ["p110", function () { brightContrast(110, 0, false); }],
    ["p120", function () { brightContrast(120, 0, false); }],
    ["p125", function () { brightContrast(125, 0, false); }],
    ["p135", function () { brightContrast(135, 0, false); }],
    ["p140", function () { brightContrast(140, 0, false); }],
    ["pn5", function () { brightContrast(-5, 0, false); }],
    ["pn10", function () { brightContrast(-10, 0, false); }],
    ["pn15", function () { brightContrast(-15, 0, false); }],
    ["pn20", function () { brightContrast(-20, 0, false); }],
    ["pn30", function () { brightContrast(-30, 0, false); }],
    ["pn40", function () { brightContrast(-40, 0, false); }],
    ["pn75", function () { brightContrast(-75, 0, false); }],
    ["pn90", function () { brightContrast(-90, 0, false); }],
    ["pn110", function () { brightContrast(-110, 0, false); }],
    ["pn125", function () { brightContrast(-125, 0, false); }],
    ["pn140", function () { brightContrast(-140, 0, false); }],
    ["q10", function () { brightContrast(0, 10, false); }],
    ["qn10", function () { brightContrast(0, -10, false); }],
    ["q90", function () { brightContrast(0, 90, false); }],
    ["qn40", function () { brightContrast(0, -40, false); }],
    ["q5", function () { brightContrast(0, 5, false); }],
    ["qn5", function () { brightContrast(0, -5, false); }],
    ["pq0", function () { brightContrast(20, -20, false); }],
    ["pq1", function () { brightContrast(-20, 20, false); }],
    ["pq2", function () { brightContrast(75, 25, false); }],
    ["pq3", function () { brightContrast(-75, -25, false); }],
    ["pq4", function () { brightContrast(120, 80, false); }],
    ["pq5", function () { brightContrast(10, 100, false); }]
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
var lf = new File(dir.fsName + "/log3.txt");
lf.encoding = "UTF-8";
lf.open("w");
lf.write(log.join("\n"));
lf.close();
