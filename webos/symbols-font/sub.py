import sys
sys.path.insert(0,sys.argv[1])
from fontTools import subset
from fontTools.ttLib import TTFont
src,out=sys.argv[2:4]
o=subset.Options(); o.layout_features=[]; o.hinting=False; o.name_IDs=[0,1,2,3,4,5,6,13,14]; o.drop_tables+=['GSUB','GPOS','GDEF','kern','FFTM']; o.notdef_outline=True
f=TTFont(src); s=subset.Subsetter(o)
r=[(0x2010,0x2027),(0x2030,0x205e),(0x20a0,0x20bf),(0x2100,0x214f),(0x2150,0x218f),(0x2190,0x21ff),(0x2200,0x22ff),(0x2300,0x23ff),(0x2400,0x2426),(0x2500,0x25ff),(0x2600,0x26ff),(0x2701,0x27bf),(0x27e6,0x27ef),(0x27f0,0x27ff),(0x2900,0x297f),(0x2b00,0x2b5f)]
s.populate(unicodes=[u for a,b in r for u in range(a,b+1)]); s.subset(f)
for n in f['name'].names:
    if n.nameID in(1,3,4): n.string='RadSurf Symbols (from DejaVu Sans)'
    if n.nameID==6: n.string='RadSurfSymbols'
f.save(out); c=f.getBestCmap(); print(len(c),'characters',[x for x in '⌘⏎↵⌃⌥⇧⌫⎋⇥⇪↩✓✕' if ord(x) not in c],'missing')
