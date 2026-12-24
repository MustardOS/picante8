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

sheet()
t("tline",400,function() poke(0x5f38,r(3)==0 and 1<<r(6) or 0,r(3)==0 and 1<<r(6) or 0,r(4)==0 and r(32) or 0,r(4)==0 and r(32) or 0) local a,b,c,d,e,g=f(-20,140),f(-20,140),f(-20,140),f(-20,140),r(128)+r(256)/256,r(64)+r(256)/256 if (r(2)==0) d=b
local i,j=(r(512)-256)/1024,(r(512)-256)/1024 local l=r(4)==0 and r(256) or 0
if (r(5)==0) then tline(a,b,c,d,e,g) else tline(a,b,c,d,e,g,i,j,l) end
return a..","..b..","..c..","..d..","..e..","..g..","..i..","..j..","..l..","..peek(0x5f38)..","..peek(0x5f39)..","..peek(0x5f3a)..","..peek(0x5f3b) end)
