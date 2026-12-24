pico-8 cartridge // http://www.pico-8.com
version 42
__lua__
s1,s2=1234,567
function r(n) s1=(s1*37+4391)&0x7fff s2=(s2*29+s1)&0x7fff return (s1^^(s2>>3)&0x7fff)%n\1 end
function rr(a,b) return a+r(b-a+1) end
function f(a,b) return r(4)==0 and rr(a,b)+r(16)/16 or rr(a,b) end
function h() local h=0 for a=0x6000,0x7ffc,4 do h=(h<<>5)^^peek4(a) end return tostr(h,1) end
function sheet() for a=0,0x1fff do poke(a,r(3)==0 and 0 or r(256)) end for a=0x2000,0x2fff do poke(a,r(3)==0 and 0 or r(256)) end for a=0x3000,0x30ff do poke(a,r(256)) end end
function env() camera() clip() fillp() pal() color(6) if (r(4)==0) camera(rr(-20,20),rr(-20,20)) if (r(4)==0) clip(rr(-5,60),rr(-5,60),rr(1,90),rr(1,90)) if (r(5)==0) fillp(r(32767)+(r(2)==0 and 0.5 or 0)+(r(3)==0 and 0.25 or 0)) if (r(5)==0) pal(r(16),r(16)) if (r(6)==0) palt(r(16),r(2)==0) end
function t(name,n,fn) for i=1,n do s1,s2=i*31&0x7fff,i*7+#name env() cls(1) local d=fn(i) or "" printh(name.." "..i.." "..d.." "..h()) end end

t("print",1,function() print("hello world",3,5,8) end)
cases={"abc\ndef","\^wwide\^-w norm","\^ttall\^-t norm","\^pbig","\^iinverted\^-i norm","\#8bg text\#0x","\fared\fcblue","a\-hb\-dc","a\|hb\|dc","\+jjmoved","tab\tb\tc","back\bspace","cr\rXX","\*8zrep","\^bborder","\^=stripes","\^#solid","\^o8ffoutline","\^oc5ax","\^d2slow","\^c3clr","\^ghome","\^hset","\^x8wide\^x4","\^y9tall\nx","\^s4a\tb","\^r5wrap this text please","\^jcdjump","\^@60000004abcdx","\^!5f110x","\^.\0\1\2\3\4\5\6\7x","\^:0102040810204080x","\^,0102040810204080y","\^;0102040810204080z","\vbdeco","\vedeco","⬅️➡️⬆️⬇️🅾️❎","█▒🐱⬇️░✽●♥","☉웃⌂⬅️😐♪🅾️◆","…➡️★⧗⬆️ˇ∧❎▤▥","あいうえお","アイウエオ","\14custom\15norm","ABCDEFGHIJKLMNOPQRSTUVWXYZ","abcdefghijklmnopqrstuvwxyz","0123456789!@#$%^&*()_+-=[]{}|;':,./<>?`~\\\"","\^w\^tboth","\^w\^bab","\^u\n^under","\^zfoo"}
-- the version the answers came from lacks the codes in these cases, or scrolls 43 by more than the screen
skip={[18]=1,[19]=1,[33]=1,[34]=1,[43]=1,[49]=1}
for i,c in ipairs(cases) do if not skip[i] then for k=0,1 do camera() clip() fillp() pal() poke(0x5f58,0) for a=0x5600,0x5dff do poke(a,a*37\3) end poke(0x5600,6,8,8,1,-1,0) cls(1) cursor(0,0) color(6) local x,y if (k==0) x,y=print(c,20,40,7) else x,y=print(c)
printh("text "..i.." "..k.." "..tostr(x).." "..tostr(y).." "..peek(0x5f26).." "..peek(0x5f27).." "..peek(0x5f25).." "..h()) end end end
t("misc",1,function() for i=1,30 do print("line "..i) end return peek(0x5f26).." "..peek(0x5f27) end)
t("misc2",1,function() cursor(5,120,3) print("abc") print("def") return peek(0x5f26).." "..peek(0x5f27) end)
t("misc3",1,function() print("aaaaaaaaaabbbbbbbbbbccccccccccdddddddddd",0,0) print(nil) print(true) print(1.5) print({}==nil) end)
