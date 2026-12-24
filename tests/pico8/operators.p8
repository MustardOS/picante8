pico-8 cartridge // http://www.pico-8.com
version 42
__lua__
for i=0x3100,0x42ff do poke(i,0) end
s1,s2=1234,567
function r() s1=(s1*37+4391)&0x7fff s2=(s2*29+s1)&0x7fff return (s1^^(s2<<3))+(s2>>>9) end
for i=0,0x7fff,7 do poke2(i,r()) poke2(0x8000+i,r()) end poke(0x5f54,0) poke(0x5f55,0x60) poke(0x5f56,0x20) poke(0x5f57,128)
for i=1,150 do local a,b=r(),rnd(1)<2 and r()%40-4 local t={a} t.x=a
local n=a t[1]>>>=b n<<>=b t.x>><=b
printh("shift "..tostr(a>>>b,1).." "..tostr(a<<>b,1).." "..tostr(a>><b,1).." "..tostr(t[1],1).." "..tostr(n,1).." "..tostr(t.x,1).." "..tostr(a>>>1.5,1).." "..tostr(3<<>b,1).." "..tostr("7">>>1,1))
printh("peek "..tostr(a,1).." "..@a.." "..tostr(%a,1).." "..tostr($a,1).." "..@(a+1).." "..tostr($a+1,1).." "..tostr(-@a).." "..tostr(@a>>>1,1).." "..tostr(#t+@1,1).." "..tostr(%a%7,1).." "..tostr(@a*2^2,1)) end
printh("pr "..tostr(1+2>>>1,1).." "..tostr(1>>>1+2,1).." "..tostr(5>>>1<<2,1).." "..tostr(5<<>1&3,1).." "..tostr(-5>>>1,1).." "..tostr(~5>>>1,1).." "..tostr(2>>>1 ..3))
printh("edge "..tostr($0xffff,1).." "..tostr(%0xffff,1).." "..tostr($0xfffe,1).." "..tostr(@-1).." "..tostr(@"12").." "..tostr(@0x5f54))
function lshr() return 99 end printh("own "..tostr(4>>>1))
for m in all({0x60,0x80}) do poke(0x5f54,m) printh("map "..@5 .." "..%5 .." "..tostr($0x1ffe,1).." "..tostr($5,1)) end
