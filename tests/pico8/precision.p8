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
poke(0x5f38,4,4,0,0)
for p in all({13,17,15,8,20,0,-1,28,32,35,48,14.9,"16",13}) do tline(p)
t("tprec"..p,60,function() local x,w,a,b=r(128),1+r(3000)/7,rr(-20,60)+r(256)/256,rr(61,150)+r(256)/256
local top=a-r(100)/3 for i=x,x+20 do tline(i,a,i,b,r(16)+r(256)/256,((a-top)/w+r(9)/8)<<4,0,16/w) top+=0.13 a+=0.13 b-=0.31 w*=0.99 end
return p end) end
for i=0,40 do cls() local wc=i*7.3+20 for x=0,127 do local t=20+x*0.17+i*0.03 local ct=ceil(t) local w=wc+x*0.21 tline(17) tline(x,ct,x,t+w,x>>>5,((ct-t)/w)<<4,0,16/w) end printh("wall "..i.." "..h()) end
for p in all({16,10,13}) do tline(p) t("tdef"..p,20,function() tline(r(128),r(128),r(128),r(128),r(30),r(30)) return p end) end
printh("ret "..tostr(tline(17)).." "..tostr(tline(13)).." "..tostr(tline()))
