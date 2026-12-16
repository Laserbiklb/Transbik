#target photoshop
// Samples of adjustments for comparison with Transbik 2: opens source.png, applies one adjustment, saves a PNG; repeats.
app.preferences.rulerUnits = Units.PIXELS;
var dir = new Folder("D:/ByLaserbik/Transbik2/adj_check");
var outDir = new Folder(dir.fsName + "/out2");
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
    ["g0", function () { levels([["Cmps", 0, 255, 1.5, 0, 255]]); }],
    ["g1", function () { levels([["Cmps", 0, 255, 3.0, 0, 255]]); }],
    ["g2", function () { levels([["Cmps", 0, 255, 5.0, 0, 255]]); }],
    ["g3", function () { levels([["Cmps", 0, 255, 9.99, 0, 255]]); }],
    ["g4", function () { levels([["Cmps", 0, 255, 0.25, 0, 255]]); }],
    ["g5", function () { levels([["Cmps", 0, 255, 0.1, 0, 255]]); }],
    ["g6", function () { levels([["Cmps", 0, 255, 1.1, 0, 255]]); }],
    ["g7", function () { levels([["Cmps", 0, 255, 2.5, 0, 255]]); }],
    ["g8", function () { levels([["Cmps", 50, 200, 2.0, 0, 255]]); }],
    ["g9", function () { levels([["Cmps", 50, 200, 3.0, 20, 220]]); }],
    ["csn100", function () { balance([-100, 0, 0], [0, 0, 0], [0, 0, 0], false); }],
    ["csn75", function () { balance([-75, 0, 0], [0, 0, 0], [0, 0, 0], false); }],
    ["csn50", function () { balance([-50, 0, 0], [0, 0, 0], [0, 0, 0], false); }],
    ["csn25", function () { balance([-25, 0, 0], [0, 0, 0], [0, 0, 0], false); }],
    ["cs25", function () { balance([25, 0, 0], [0, 0, 0], [0, 0, 0], false); }],
    ["cs50", function () { balance([50, 0, 0], [0, 0, 0], [0, 0, 0], false); }],
    ["cs75", function () { balance([75, 0, 0], [0, 0, 0], [0, 0, 0], false); }],
    ["cmn100", function () { balance([0, 0, 0], [-100, 0, 0], [0, 0, 0], false); }],
    ["cmn75", function () { balance([0, 0, 0], [-75, 0, 0], [0, 0, 0], false); }],
    ["cmn50", function () { balance([0, 0, 0], [-50, 0, 0], [0, 0, 0], false); }],
    ["cmn25", function () { balance([0, 0, 0], [-25, 0, 0], [0, 0, 0], false); }],
    ["cm25", function () { balance([0, 0, 0], [25, 0, 0], [0, 0, 0], false); }],
    ["cm50", function () { balance([0, 0, 0], [50, 0, 0], [0, 0, 0], false); }],
    ["cm75", function () { balance([0, 0, 0], [75, 0, 0], [0, 0, 0], false); }],
    ["chn100", function () { balance([0, 0, 0], [0, 0, 0], [-100, 0, 0], false); }],
    ["chn75", function () { balance([0, 0, 0], [0, 0, 0], [-75, 0, 0], false); }],
    ["chn50", function () { balance([0, 0, 0], [0, 0, 0], [-50, 0, 0], false); }],
    ["chn25", function () { balance([0, 0, 0], [0, 0, 0], [-25, 0, 0], false); }],
    ["ch25", function () { balance([0, 0, 0], [0, 0, 0], [25, 0, 0], false); }],
    ["ch50", function () { balance([0, 0, 0], [0, 0, 0], [50, 0, 0], false); }],
    ["ch75", function () { balance([0, 0, 0], [0, 0, 0], [75, 0, 0], false); }],
    ["cx1", function () { balance([50, 0, 0], [50, 0, 0], [0, 0, 0], false); }],
    ["cx2", function () { balance([0, 0, 0], [50, 0, 0], [50, 0, 0], false); }],
    ["cx3", function () { balance([-50, 0, 0], [0, 0, 0], [50, 0, 0], false); }],
    ["cx4", function () { balance([40, 0, 0], [-60, 0, 0], [80, 0, 0], false); }],
    ["cx5", function () { balance([0, 30, -70], [20, -40, 60], [-10, 50, 0], false); }],
    ["cx6", function () { balance([0, 30, -70], [20, -40, 60], [-10, 50, 0], true); }],
    ["cx7", function () { balance([100, 0, 0], [0, 0, 0], [0, 0, 0], true); }],
    ["cx8", function () { balance([0, 0, 0], [0, 0, 0], [0, 0, 100], true); }],
    ["bn100", function () { brightContrast(-100, 0, false); }],
    ["bn50", function () { brightContrast(-50, 0, false); }],
    ["bn25", function () { brightContrast(-25, 0, false); }],
    ["b25", function () { brightContrast(25, 0, false); }],
    ["b50", function () { brightContrast(50, 0, false); }],
    ["b75", function () { brightContrast(75, 0, false); }],
    ["kn25", function () { brightContrast(0, -25, false); }],
    ["k25", function () { brightContrast(0, 25, false); }],
    ["k75", function () { brightContrast(0, 75, false); }],
    ["bk0", function () { brightContrast(-50, 50, false); }],
    ["bk1", function () { brightContrast(50, -50, false); }],
    ["bk2", function () { brightContrast(100, 100, false); }],
    ["bk3", function () { brightContrast(-100, -50, false); }],
    ["bk4", function () { brightContrast(25, 25, false); }],
    ["h1", function () { hueSat(30, 0, 10, false); }],
    ["h2", function () { hueSat(0, 20, 10, false); }],
    ["h3", function () { hueSat(30, 20, 0, false); }],
    ["h4", function () { hueSat(0, -30, -20, false); }],
    ["h5", function () { hueSat(180, 0, 0, false); }],
    ["h6", function () { hueSat(0, 20, 0, false); }],
    ["h7", function () { hueSat(-45, 60, -25, false); }]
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
var lf = new File(dir.fsName + "/log2.txt");
lf.encoding = "UTF-8";
lf.open("w");
lf.write(log.join("\n"));
lf.close();
