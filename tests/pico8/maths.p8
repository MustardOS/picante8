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

function p(n,...) local s="" local a=pack(...) for i=1,a.n do s..=" "..tostr(a[i],1) end printh(n..s) end
function big() local x=(r(32767)<<1|r(2))+((r(32767)<<1|r(2))>>>16)
if r(3)==0 then x=-x end
if r(3)==0 then x=x>>r(16) end
return x end
for i=0,160 do local x,y=big(),big() if r(2)==0 then y=y>>r(16) end
p("trig "..i,x,sin(x),cos(x),atan2(x,y),atan2(y,x)) p("sqrt "..i,x,sqrt(x)) p("mul "..i,x,y,x*y) p("div "..i,x,y,x/y,x\y) p("mod "..i,x,y,x%y) p("flr "..i,x,flr(x),ceil(x),abs(x),sgn(x)) p("mid "..i,mid(x,y,3),min(x,y),max(x,y),mid(x),max(x),min(x))
p("bit "..i,x,y,x&y,x|y,x^^y,~x,band(x,y),bor(x,y),bxor(x,y),bnot(x)) local n=r(40)-4 p("shift "..i,x,n,x<<n,x>>n,x>>>n,x<<>n,x>><n,shl(x,n),shr(x,n),lshr(x,n),rotl(x,n),rotr(x,n)) printh("str "..i.." "..x.." "..y.." "..tostr(x,2).." "..tostr(x,3).." "..tostr(x,true)) p("pow "..i,x,x^2,x^3,x^0.5,2^(x/2048),x^-1) end
for i=0,200 do p("sin "..i,sin(i/200),cos(i/200),sin(i/1000),cos(i/1000),sin(-i/64),atan2(i-100,i*3-250)) end
for b in all({0,0.5,1,2,3,10,-2,-3,0.1}) do for e in all({0,0.5,1,2,3,-1,-2,4.5,10,15}) do p("powt "..b..","..e,b,e,b^e) end end
for v in all({"1","-1","0x10","0x.8","1.5","1e3","abc","",".5","5.","0b101","0b1.1","-0x8","  7","7 ","32768","40000","99999","0xffff.ffff","0xfffff","1.23456789","-.5","+5","0.00001","--1","0x","0x1g","1..2","1.2.3","1_0","nan","inf","0X10","0B11","-32768","-32769"}) do printh("tonum "..v..": "..tostr(tonum(v),1).." "..tostr(tonum(v,1),1).." "..tostr(tonum(v,2),1).." "..tostr(tonum(v,4),1).." "..tostr(tonum(v,3),1)) end
