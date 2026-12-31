#include "engine/Catalog.h"
#include "engine/TextRenderer.h"

namespace rc {

// Pictures are stored top row first, so uv (0,0) is the top left corner everywhere.
static const char* kNoise = R"(
float rnd(vec2 v){ return fract(sin(dot(v, vec2(12.9898, 78.233))) * 43758.5453); }
float noise(vec2 v){ vec2 i = floor(v), f = fract(v); f = f*f*(3.0-2.0*f);
  return mix(mix(rnd(i), rnd(i+vec2(1,0)), f.x), mix(rnd(i+vec2(0,1)), rnd(i+vec2(1,1)), f.x), f.y); }
float fbm(vec2 v){ return 0.5*noise(v) + 0.3*noise(v*2.1+3.7) + 0.2*noise(v*4.3+9.1); }
float lum(vec3 c){ return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
const float PI = 3.14159265;
)";

QByteArray effectPrelude() {
    return QByteArray("#version 330 core\nin vec2 uv; out vec4 o;\nuniform sampler2D tex; uniform vec2 res; uniform float time; uniform float p[8];\n"
                      "vec4 src(vec2 u){ return texture(tex, u); }\n"
                      "vec4 inside(vec2 u){ return (u.x<0.0||u.y<0.0||u.x>1.0||u.y>1.0) ? vec4(0) : texture(tex, u); }\n"
                      "vec2 mirrorUv(vec2 u){ return 1.0 - abs(1.0 - mod(u, 2.0)); }\n") + kNoise;
}
QByteArray transitionPrelude() {
    return QByteArray("#version 330 core\nin vec2 uv; out vec4 o;\nuniform sampler2D ta, tb; uniform float t; uniform float asp;\n"
                      "vec4 A(vec2 u){ return (u.x<0.0||u.y<0.0||u.x>1.0||u.y>1.0) ? vec4(0) : texture(ta, u); }\n"
                      "vec4 B(vec2 u){ return (u.x<0.0||u.y<0.0||u.x>1.0||u.y>1.0) ? vec4(0) : texture(tb, u); }\n"
                      "vec2 mirrorUv(vec2 u){ return 1.0 - abs(1.0 - mod(u, 2.0)); }\n"
                      "float ease(float x){ return x<0.5 ? 4.0*x*x*x : 1.0-pow(-2.0*x+2.0,3.0)/2.0; }\n") + kNoise;
}

const QVector<EffectDef>& effects() {
    static const ParamDef amt{"Amount", 0, 100, 50}, spd{"Speed", 0, 100, 50}, strength{"Strength", 0, 100, 100};
    static const QVector<EffectDef> list{
        // ---- blur & focus
        {"blur", "Gaussian blur", "Blur", false, {{"Amount", 0, 100, 25}}, ""},
        {"zoomblur", "Zoom blur", "Blur", false, {{"Amount", 0, 100, 35}}, R"(
vec4 fx(vec2 uv){ vec4 s=vec4(0); float j=rnd(uv*res)*0.9; for(int i=0;i<28;i++){ float k=(float(i)+j)/28.0; s+=src(0.5+(uv-0.5)*(1.0-k*p[0]*0.005)); } return s/28.0; })"},
        {"dirblur", "Motion blur", "Blur", false, {{"Amount", 0, 100, 35}, {"Angle", 0, 180, 0}}, R"(
vec4 fx(vec2 uv){ vec4 s=vec4(0); float a=radians(p[1]); vec2 d=vec2(cos(a)*res.y/res.x,sin(a))*p[0]*0.0025; for(int i=0;i<31;i++) s+=src(uv+d*(float(i)/15.0-1.0)); return s/31.0; })"},
        {"tilt", "Tilt shift", "Blur", false, {{"Amount", 0, 100, 50}, {"Position", 0, 100, 50}, {"Focus width", 0, 100, 25}}, R"(
vec4 fx(vec2 uv){ float d=smoothstep(p[2]*0.005,p[2]*0.005+0.3,abs(uv.y-p[1]*0.01)); vec4 s=vec4(0); float w=0.0;
 for(int i=0;i<48;i++){ float r=sqrt((float(i)+0.5)/48.0), a=float(i)*2.39996; s+=src(uv+vec2(cos(a)*res.y/res.x,sin(a))*r*d*p[0]*0.0005); w+=1.0; } return s/w; })"},
        {"glow", "Glow", "Light", false, {{"Amount", 0, 100, 50}, {"Threshold", 0, 100, 45}}, R"(
vec4 fx(vec2 uv){ vec4 c=src(uv); vec3 g=vec3(0); for(int i=0;i<64;i++){ float r=sqrt((float(i)+0.5)/64.0)*0.06, a=float(i)*2.39996; vec3 s=src(uv+vec2(cos(a)*res.y/res.x,sin(a))*r).rgb; g+=s*smoothstep(p[1]*0.01,1.0,lum(s))*(1.0-r*10.0); }
 g*=p[0]*0.0011; return vec4(1.0-(1.0-min(c.rgb,1.0))*(1.0-min(g,1.0)*c.a), c.a); })"},
        // ---- light
        {"leak", "Light leak", "Light", false, {amt, spd}, R"(
vec4 fx(vec2 uv){ vec4 c=src(uv); float s=time*p[1]*0.012; float a=fbm(vec2(uv.x*1.3-s,uv.y*0.8+s*0.6)); float e=smoothstep(0.45,0.95,a+0.35*(1.0-uv.x)*sin(s*1.7+1.0)); vec3 l=mix(vec3(1.0,0.35,0.1),vec3(1.0,0.75,0.3),uv.y)*e*p[0]*0.016; return vec4(c.a-(c.a-min(c.rgb,c.a))*(1.0-min(l,1.0)), c.a); })"},
        {"bokeh", "Bokeh lights", "Light", false, {amt, spd}, R"(
vec4 fx(vec2 uv){ vec4 c=src(uv); vec2 q=vec2(uv.x*res.x/res.y,uv.y); vec3 l=vec3(0); for(int i=0;i<22;i++){ float f=float(i); vec2 pos=vec2(rnd(vec2(f,1.0))*res.x/res.y, fract(rnd(vec2(f,2.0))-time*p[1]*0.0006*(0.4+rnd(vec2(f,3.0))))); float r=0.03+0.07*rnd(vec2(f,4.0)); float d=length(q-pos); float m=smoothstep(r,r*0.86,d)*(0.35+0.65*smoothstep(r*0.55,r,d)); l+=m*mix(vec3(1.0,0.7,0.35),vec3(0.6,0.75,1.0),rnd(vec2(f,5.0)))*(0.5+0.5*sin(time*1.3+f*2.0)); } l*=p[0]*0.009; return vec4(c.rgb+(c.a-c.rgb)*min(l,1.0),c.a); })"},
        {"strobe", "Strobe", "Light", false, {amt, spd}, R"(
vec4 fx(vec2 uv){ vec4 c=src(uv); float k=step(0.5,fract(time*(1.0+p[1]*0.14)))*p[0]*0.01; return vec4(mix(c.rgb,vec3(c.a),k),c.a); })"},
        // ---- distortion
        {"glitch", "Glitch", "Distort", false, {amt, spd}, R"(
vec4 fx(vec2 uv){ float s=floor(time*(4.0+p[1]*0.25)); float on=step(0.35,rnd(vec2(s,7.0))); float k=p[0]*0.01*on; float b=floor(uv.y*(6.0+20.0*rnd(vec2(s,1.0)))); float h=(rnd(vec2(b,s))-0.5)*step(0.6,rnd(vec2(b,s+3.0)))*0.25*k; vec2 u=uv+vec2(h,0); float d=0.018*k*(rnd(vec2(s,9.0))*2.0-0.6);
 vec4 g=src(u); return vec4(src(u+vec2(d,0)).r,g.g,src(u-vec2(d,0)).b,g.a); })"},
        {"rgbsplit", "RGB split", "Distort", false, {{"Amount", 0, 100, 30}, {"Angle", 0, 360, 0}}, R"(
vec4 fx(vec2 uv){ float a=radians(p[1]); vec2 d=vec2(cos(a),sin(a))*p[0]*0.0004; vec4 r=src(uv+d),g=src(uv),b=src(uv-d); return vec4(r.r,g.g,b.b,max(g.a,max(r.a,b.a))); })"},
        {"shake", "Camera shake", "Distort", false, {{"Amount", 0, 100, 35}, spd}, R"(
vec4 fx(vec2 uv){ float s=time*(1.0+p[1]*0.18), k=p[0]*0.0006; vec2 d=vec2(noise(vec2(s,1.3))-0.5,noise(vec2(s,8.1))-0.5)*2.0*k; float r=(noise(vec2(s,4.7))-0.5)*k*1.5; vec2 q=(uv-0.5)*vec2(res.x/res.y,1.0)*(1.0-2.4*k); q=mat2(cos(r),sin(r),-sin(r),cos(r))*q; return src(mirrorUv(q*vec2(res.y/res.x,1.0)+0.5+d)); })"},
        {"pulse", "Zoom pulse", "Distort", false, {{"Amount", 0, 100, 35}, spd}, R"(
vec4 fx(vec2 uv){ float b=fract(time*(0.5+p[1]*0.035)); float k=1.0-p[0]*0.003*pow(1.0-b,3.0); return src(0.5+(uv-0.5)*k); })"},
        {"fisheye", "Fisheye", "Distort", false, {{"Amount", -100, 100, 50}}, R"(
vec4 fx(vec2 uv){ vec2 q=(uv-0.5)*vec2(res.x/res.y,1.0); float r2=dot(q,q), m=0.25*(1.0+res.x*res.x/res.y/res.y), k=p[0]*0.012; float f=k>=0.0?(1.0+k*r2)/(1.0+k*m):1.0+k*0.6*(m-r2); return inside(0.5+q*f*vec2(res.y/res.x,1.0)); })"},
        {"wave", "Wave", "Distort", false, {{"Amount", 0, 100, 30}, {"Frequency", 0, 100, 30}, spd}, R"(
vec4 fx(vec2 uv){ float w=4.0+p[1]*0.4, s=time*p[2]*0.08; vec2 u=uv+vec2(sin(uv.y*w+s),cos(uv.x*w+s*0.8))*p[0]*0.0005; return src(mirrorUv(u)); })"},
        {"mirror", "Mirror", "Distort", false, {{"Position", 0, 100, 50}, {"Vertical", 0, 1, 0}}, R"(
vec4 fx(vec2 uv){ float m=p[0]*0.01; if(p[1]<0.5) uv.x=uv.x>m?2.0*m-uv.x:uv.x; else uv.y=uv.y>m?2.0*m-uv.y:uv.y; return src(mirrorUv(uv)); })"},
        {"kaleido", "Kaleidoscope", "Distort", false, {{"Segments", 3, 16, 6}, {"Spin", 0, 100, 20}}, R"(
vec4 fx(vec2 uv){ vec2 q=(uv-0.5)*vec2(res.x/res.y,1.0); float s=PI*2.0/floor(p[0]+0.5), a=atan(q.y,q.x)+time*p[1]*0.01; a=abs(mod(a,s)-s*0.5)+time*p[1]*0.006; vec2 d=length(q)*vec2(cos(a),sin(a)); return src(mirrorUv(d*vec2(res.y/res.x,1.0)+0.5)); })"},
        {"tiles", "Multi screen", "Distort", false, {{"Screens", 2, 6, 2}}, R"(
vec4 fx(vec2 uv){ return src(fract(uv*floor(p[0]+0.5))); })"},
        // ---- stylise
        {"pixelate", "Pixelate", "Stylise", false, {{"Size", 1, 100, 25}}, R"(
vec4 fx(vec2 uv){ vec2 n=vec2(res.x/res.y,1.0)*max(4.0,400.0/p[0]); vec4 s=vec4(0); for(int i=0;i<4;i++) for(int j=0;j<4;j++) s+=src((floor(uv*n)+(vec2(i,j)+0.5)/4.0)/n); return s/16.0; })"},
        {"halftone", "Halftone", "Stylise", false, {{"Dot size", 1, 100, 25}}, R"(
vec4 fx(vec2 uv){ float n=600.0/(3.0+p[0]*0.4); mat2 m=mat2(0.866,0.5,-0.5,0.866); vec2 q=m*(uv*vec2(res.x/res.y,1.0))*n; vec2 c=(inverse(m)*((floor(q)+0.5)/n))*vec2(res.y/res.x,1.0); vec4 s=src(c); float r=sqrt(1.0-lum(s.rgb))*0.72; float d=length(fract(q)-0.5), w=fwidth(q.x); return vec4(mix(s.rgb*0.35,vec3(s.a),smoothstep(r-w,r+w,d)),s.a); })"},
        {"neon", "Neon edges", "Stylise", false, {{"Amount", 0, 100, 70}}, R"(
vec4 fx(vec2 uv){ vec2 d=1.6/vec2(1080.0*res.x/res.y,1080.0); vec3 gx=vec3(0),gy=vec3(0); for(int i=-1;i<=1;i++){ float w=2.0-abs(float(i)); gx+=w*(src(uv+d*vec2(1,i)).rgb-src(uv+d*vec2(-1,i)).rgb); gy+=w*(src(uv+d*vec2(i,1)).rgb-src(uv+d*vec2(i,-1)).rgb); } vec4 c=src(uv); vec3 e=sqrt(gx*gx+gy*gy); float a=time*0.6+uv.x*3.0+uv.y*2.0; vec3 h=0.55+0.45*cos(a+vec3(0,2.1,4.2)); return vec4(min(mix(c.rgb,c.rgb*0.12+e*h*1.8,p[0]*0.01),c.a),c.a); })"},
        {"sketch", "Pencil sketch", "Stylise", false, {{"Strength", 0, 100, 100}}, R"(
vec4 fx(vec2 uv){ vec2 d=1.2/vec2(1080.0*res.x/res.y,1080.0); float gx=0.0,gy=0.0; for(int i=-1;i<=1;i++){ float w=2.0-abs(float(i)); gx+=w*(lum(src(uv+d*vec2(1,i)).rgb)-lum(src(uv+d*vec2(-1,i)).rgb)); gy+=w*(lum(src(uv+d*vec2(i,1)).rgb)-lum(src(uv+d*vec2(i,-1)).rgb)); } vec4 c=src(uv); float l=lum(c.rgb), h=0.5+0.5*sin((uv.x*res.x/res.y+uv.y)*900.0); float v=1.0-clamp(sqrt(gx*gx+gy*gy)*2.2,0.0,1.0); v*=mix(1.0,0.72+0.28*h,smoothstep(0.55,0.15,l)); return vec4(mix(c.rgb,vec3(v)*vec3(0.97,0.96,0.93)*c.a,p[0]*0.01),c.a); })"},
        {"poster", "Posterise", "Stylise", false, {{"Levels", 2, 16, 5}}, R"(
vec4 fx(vec2 uv){ vec4 c=src(uv); float n=floor(p[0]+0.5)-1.0; vec3 k=c.a>0.0?c.rgb/c.a:c.rgb; return vec4(floor(clamp(k,0.0,1.0)*n+0.5)/n*c.a,c.a); })"},
        // ---- film & screen
        {"grain", "Film grain", "Film", false, {{"Amount", 0, 100, 35}}, R"(
vec4 fx(vec2 uv){ vec4 c=src(uv); vec2 q=floor(uv*vec2(res.x/res.y,1.0)*900.0); float n=rnd(q+fract(floor(time*24.0)*0.137)*91.0)+rnd(q*1.7+fract(floor(time*24.0)*0.231)*53.0)-1.0; float l=lum(c.rgb); return vec4(clamp(c.rgb+n*p[0]*0.0028*(1.0-0.6*abs(l*2.0-1.0))*c.a,0.0,c.a),c.a); })"},
        {"oldfilm", "Old film", "Film", false, {{"Amount", 0, 100, 70}}, R"(
vec4 fx(vec2 uv){ float s=floor(time*14.0), k=p[0]*0.01; vec2 u=uv+vec2(0.0,(rnd(vec2(s,2.0))-0.5)*0.008*k); vec4 c=src(clamp(u,0.0,1.0)); float l=lum(c.rgb); vec3 e=mix(c.rgb,l*vec3(1.08,0.94,0.72),k); e*=1.0+(rnd(vec2(s,5.0))-0.5)*0.18*k; float x=rnd(vec2(s,11.0)); e+=c.a*step(0.55,rnd(vec2(s,12.0)))*smoothstep(0.0015,0.0,abs(uv.x-x))*0.35*k; vec2 q=vec2(uv.x*res.x/res.y,uv.y); for(int i=0;i<4;i++){ vec2 b=vec2(rnd(vec2(s,float(i)*3.1))*res.x/res.y,rnd(vec2(s,float(i)*7.7))); e*=1.0-k*0.8*smoothstep(0.006,0.002,length(q-b)*(1.0+noise(q*90.0))); } e+=(rnd(uv*res+s)-0.5)*0.12*k*c.a; vec2 v=uv-0.5; e*=1.0-dot(v,v)*1.3*k; return vec4(clamp(e,0.0,c.a),c.a); })"},
        {"vhs", "VHS tape", "Film", false, {{"Amount", 0, 100, 60}}, R"(
vec4 fx(vec2 uv){ float k=p[0]*0.01, y=floor(uv.y*240.0); float j=(rnd(vec2(y,floor(time*30.0)))-0.5)*0.004*k; float band=smoothstep(0.06,0.0,abs(fract(uv.y-time*0.13)-0.5)); vec2 u=uv+vec2(j+band*0.02*k*sin(uv.y*160.0+time*30.0),0); float d=0.006*k; vec4 g=src(u); vec3 c=vec3(src(u+vec2(d,0)).r,g.g,src(u-vec2(d,0)).b); c=mix(c,mix(vec3(lum(c)),c,1.35),k); c*=1.0-0.18*k*step(0.5,fract(uv.y*240.0)); c+=(rnd(vec2(y,uv.x*300.0+time))-0.5)*0.10*k*g.a+band*0.06*k*g.a; return vec4(clamp(c,0.0,g.a),g.a); })"},
        {"crt", "CRT screen", "Film", false, {{"Amount", 0, 100, 70}}, R"(
vec4 fx(vec2 uv){ float k=p[0]*0.01; vec2 q=uv*2.0-1.0; q*=1.0+k*0.09*vec2(q.y*q.y,q.x*q.x); vec2 u=q*0.5+0.5; vec4 c=inside(u); float l=0.5+0.5*cos(u.y*PI*2.0*270.0); vec3 m=0.75+0.25*cos(u.x*PI*2.0*270.0*res.x/res.y+vec3(0,2.1,4.2)); c.rgb*=mix(vec3(1),(0.65+0.45*l)*m*1.35,k); c.rgb*=1.0-0.35*k*dot(q,q)*0.5; return vec4(min(c.rgb,c.a),c.a); })"},
        {"bars", "Cinema bars", "Film", false, {{"Size", 0, 40, 12}}, R"(
vec4 fx(vec2 uv){ vec4 c=src(uv); float e=p[0]*0.01; return (uv.y<e||uv.y>1.0-e)?vec4(0,0,0,1):c; })"},
        {"snow", "Snow", "Film", false, {amt, spd}, R"(
vec4 fx(vec2 uv){ vec4 c=src(uv); float s=0.0; for(int i=1;i<=6;i++){ float f=float(i), z=4.0+f*4.0; vec2 q=vec2(uv.x*res.x/res.y,uv.y)*z; q.y-=time*(0.6+p[1]*0.03)*(1.0+0.15*f); q.x+=sin(time*0.6+f*1.7+q.y*0.3)*0.4; vec2 g=floor(q); vec2 h=fract(q)-0.5-(vec2(rnd(g+f),rnd(g+f*3.3))-0.5)*0.7; s+=step(1.0-p[0]*0.007,rnd(g*1.3+f*5.1))*smoothstep(0.12,0.02,length(h))*(1.0-f*0.09); } s=min(s,1.0); return vec4(mix(c.rgb,vec3(c.a),s*0.9),c.a); })"},

        // ---- colour looks
        {"cinema", "Teal & orange", "Looks", true, {strength}, "vec3 look(vec3 c, vec2 uv){ float l=lum(c); vec3 s=mix(vec3(0.0,0.09,0.13),vec3(0.12,0.05,-0.05),smoothstep(0.15,0.75,l)); c=mix(vec3(l),c,1.12)+s; return mix(c,c*c*(3.0-2.0*c),0.45); }"},
        {"bw", "Black & white", "Looks", true, {strength}, "vec3 look(vec3 c, vec2 uv){ return vec3(lum(c)); }"},
        {"noir", "Noir", "Looks", true, {strength}, "vec3 look(vec3 c, vec2 uv){ float l=dot(c,vec3(0.45,0.45,0.1)); l=smoothstep(0.08,0.85,l); vec2 v=uv-0.5; return vec3(l)*(1.0-dot(v,v)*1.2); }"},
        {"sepia", "Sepia", "Looks", true, {strength}, "vec3 look(vec3 c, vec2 uv){ float l=lum(c); return vec3(l*1.12+0.03,l*0.93+0.01,l*0.70); }"},
        {"vintage", "Vintage", "Looks", true, {strength}, "vec3 look(vec3 c, vec2 uv){ c=mix(vec3(lum(c)),c,0.72); c=c*vec3(1.04,0.96,0.82)+vec3(0.055,0.035,0.06); vec2 v=uv-0.5; return c*(1.0-dot(v,v)*0.55); }"},
        {"faded", "Faded film", "Looks", true, {strength}, "vec3 look(vec3 c, vec2 uv){ c=mix(vec3(lum(c)),c,0.78); return c*0.80+vec3(0.105,0.115,0.13); }"},
        {"warm", "Warm sun", "Looks", true, {strength}, "vec3 look(vec3 c, vec2 uv){ return pow(max(c,0.0),vec3(0.90,0.98,1.16))*vec3(1.04,1.0,0.93); }"},
        {"cool", "Cool blue", "Looks", true, {strength}, "vec3 look(vec3 c, vec2 uv){ return pow(max(c,0.0),vec3(1.14,1.02,0.90))*vec3(0.95,1.0,1.05); }"},
        {"golden", "Golden hour", "Looks", true, {strength}, "vec3 look(vec3 c, vec2 uv){ float l=lum(c); c=mix(c,vec3(1.0,0.72,0.36)*(l*1.15+0.04),0.34); return 1.0-(1.0-c)*(1.0-vec3(0.10,0.05,0.0)*(1.0-uv.y)); }"},
        {"cyber", "Cyberpunk", "Looks", true, {strength}, "vec3 look(vec3 c, vec2 uv){ float l=lum(c); vec3 g=mix(vec3(0.10,0.02,0.34),mix(vec3(0.95,0.10,0.62),vec3(0.22,0.95,1.0),smoothstep(0.4,0.85,l)),smoothstep(0.05,0.55,l)); return mix(c*1.05,g,0.52); }"},
        {"bleach", "Bleach bypass", "Looks", true, {strength}, "vec3 look(vec3 c, vec2 uv){ float l=lum(c); vec3 g=vec3(l); vec3 m=mix(2.0*c*g,1.0-2.0*(1.0-c)*(1.0-g),step(0.5,l)); return mix(mix(g,c,0.55),m,0.6); }"},
        {"moody", "Moody", "Looks", true, {strength}, "vec3 look(vec3 c, vec2 uv){ c=mix(vec3(lum(c)),c,0.72); c=pow(max(c,0.0),vec3(1.28))*vec3(0.95,1.0,1.05)+vec3(0.012,0.022,0.032); vec2 v=uv-0.5; return c*(1.0-dot(v,v)*0.7); }"},
        {"forest", "Forest", "Looks", true, {strength}, "vec3 look(vec3 c, vec2 uv){ c=pow(max(c,0.0),vec3(1.10,0.95,1.10)); return mix(vec3(lum(c)),c,0.92)*vec3(0.95,1.03,0.92)+vec3(0.0,0.012,0.006); }"},
        {"pastel", "Pastel", "Looks", true, {strength}, "vec3 look(vec3 c, vec2 uv){ c=mix(vec3(lum(c)),c,0.85); c=1.0-pow(1.0-clamp(c,0.0,1.0),vec3(1.45)); return c*0.86+vec3(0.12,0.09,0.12); }"},
        {"punch", "Punchy", "Looks", true, {strength}, "vec3 look(vec3 c, vec2 uv){ c=mix(vec3(lum(c)),c,1.42); c=clamp(c,0.0,1.0); return mix(c,c*c*(3.0-2.0*c),0.6); }"},
        {"night", "Day for night", "Looks", true, {strength}, "vec3 look(vec3 c, vec2 uv){ float l=lum(c); return mix(vec3(l),c,0.35)*vec3(0.26,0.38,0.66)*1.05; }"},
        {"red", "Red room", "Looks", true, {strength}, "vec3 look(vec3 c, vec2 uv){ float l=lum(c); return vec3(l*1.15,l*0.16,l*0.13)+vec3(0.03,0.0,0.0); }"},
        {"duo", "Duotone", "Looks", true, {strength}, "vec3 look(vec3 c, vec2 uv){ return mix(vec3(0.16,0.05,0.38),vec3(1.0,0.82,0.42),smoothstep(0.05,0.92,lum(c))); }"},
        {"invert", "Negative", "Looks", true, {strength}, "vec3 look(vec3 c, vec2 uv){ return 1.0-clamp(c,0.0,1.0); }"},
    };
    return list;
}

const QVector<TransitionDef>& transitionDefs() {
    static const QVector<TransitionDef> list{
        {"dissolve", "Dissolve", "Basic", "vec4 tr(vec2 u){ return mix(A(u),B(u),t); }"},
        {"fadeblack", "Fade through black", "Basic", "vec4 tr(vec2 u){ vec4 k=vec4(0,0,0,1); return t<0.5?mix(A(u),k,t*2.0):mix(k,B(u),t*2.0-1.0); }"},
        {"fadewhite", "Fade through white", "Basic", "vec4 tr(vec2 u){ vec4 k=vec4(1); return t<0.5?mix(A(u),k,t*2.0):mix(k,B(u),t*2.0-1.0); }"},
        {"grain", "Film dissolve", "Basic", "vec4 tr(vec2 u){ float n=fbm(u*vec2(asp,1.0)*9.0)*0.7+rnd(u)*0.3; return mix(A(u),B(u),smoothstep(n-0.12,n+0.12,t*1.24-0.12)); }"},
        {"blur", "Blur", "Basic", "vec4 tr(vec2 u){ float k=(1.0-abs(t*2.0-1.0))*0.045; vec4 a=vec4(0),b=vec4(0); for(int i=0;i<40;i++){ float r=sqrt((float(i)+0.5)/40.0),g=float(i)*2.39996; vec2 d=vec2(cos(g)/asp,sin(g))*r*k; a+=texture(ta,u+d); b+=texture(tb,u+d); } return mix(a,b,smoothstep(0.25,0.75,t))/40.0; }"},
        {"flash", "Flash", "Basic", "vec4 tr(vec2 u){ vec4 c=t<0.4?A(u):B(u); float f=t<0.4?t/0.4:1.0-(t-0.4)/0.6; f=f*f; return c+(vec4(1)-c)*f; }"},

        {"wipel", "Wipe left", "Wipe", "vec4 tr(vec2 u){ return mix(A(u),B(u),smoothstep(-0.02,0.0,u.x-(1.0-t*1.02))); }"},
        {"wiper", "Wipe right", "Wipe", "vec4 tr(vec2 u){ return mix(A(u),B(u),smoothstep(-0.02,0.0,(t*1.02)-u.x)); }"},
        {"wipeu", "Wipe up", "Wipe", "vec4 tr(vec2 u){ return mix(A(u),B(u),smoothstep(-0.02,0.0,u.y-(1.0-t*1.02))); }"},
        {"wiped", "Wipe down", "Wipe", "vec4 tr(vec2 u){ return mix(A(u),B(u),smoothstep(-0.02,0.0,(t*1.02)-u.y)); }"},
        {"diag", "Diagonal", "Wipe", "vec4 tr(vec2 u){ return mix(A(u),B(u),smoothstep(-0.03,0.03,t*1.06-0.03-(u.x+u.y)*0.5)); }"},
        {"clock", "Clock", "Wipe", "vec4 tr(vec2 u){ vec2 q=(u-0.5)*vec2(asp,1.0); float a=atan(q.x,-q.y)/(2.0*PI); a=a<0.0?a+1.0:a; return mix(A(u),B(u),step(a,t)); }"},
        {"circleopen", "Circle open", "Wipe", "vec4 tr(vec2 u){ float d=length((u-0.5)*vec2(asp,1.0)), r=t*(length(vec2(asp,1.0))*0.5+0.02); return mix(B(u),A(u),smoothstep(r-0.012,r,d)); }"},
        {"circleclose", "Circle close", "Wipe", "vec4 tr(vec2 u){ float d=length((u-0.5)*vec2(asp,1.0)), r=(1.0-t)*(length(vec2(asp,1.0))*0.5+0.02); return mix(A(u),B(u),smoothstep(r-0.012,r,d)); }"},
        {"barn", "Barn doors", "Wipe", "vec4 tr(vec2 u){ return mix(A(u),B(u),smoothstep(0.0,0.015,t*0.516-abs(u.x-0.5))); }"},
        {"blinds", "Blinds", "Wipe", "vec4 tr(vec2 u){ return mix(A(u),B(u),smoothstep(0.0,0.06,t*1.07-fract(u.y*9.0))); }"},
        {"checker", "Checkerboard", "Wipe", "vec4 tr(vec2 u){ vec2 g=floor(u*vec2(10.0*asp/1.7778,6.0)); float d=mod(g.x+g.y,2.0)*0.5; return mix(A(u),B(u),step(fract(u.x*10.0*asp/1.7778),clamp((t-d)*2.0,0.0,1.0))); }"},
        {"heart", "Heart", "Wipe", "vec4 tr(vec2 u){ vec2 q=(u-vec2(0.5,0.46))*vec2(asp,-1.0)/max(0.0001,t*t*3.2); q.x=abs(q.x); q.y=q.y-0.62*sqrt(q.x); return mix(A(u),B(u),smoothstep(0.52,0.49,length(q))); }"},

        {"pushl", "Push left", "Move", "vec4 tr(vec2 u){ float e=ease(t); u.x+=e; return u.x<1.0?A(u):B(u-vec2(1,0)); }"},
        {"pushr", "Push right", "Move", "vec4 tr(vec2 u){ float e=ease(t); u.x-=e; return u.x>0.0?A(u):B(u+vec2(1,0)); }"},
        {"pushu", "Push up", "Move", "vec4 tr(vec2 u){ float e=ease(t); u.y+=e; return u.y<1.0?A(u):B(u-vec2(0,1)); }"},
        {"pushd", "Push down", "Move", "vec4 tr(vec2 u){ float e=ease(t); u.y-=e; return u.y>0.0?A(u):B(u+vec2(0,1)); }"},
        {"slidel", "Slide over", "Move", "vec4 tr(vec2 u){ float e=ease(t); vec2 b=u-vec2(1.0-e,0); vec4 a=A(u); a.rgb*=1.0-0.45*e; vec4 f=B(b); return f+a*(1.0-f.a); }"},
        {"slidedown", "Drop in", "Move", "vec4 tr(vec2 u){ float e=t<0.7?pow(t/0.7,2.0):1.0-0.06*sin((t-0.7)/0.3*PI); vec4 f=B(u+vec2(0,1.0-e)); return f+A(u)*(1.0-f.a); }"},
        {"whip", "Whip pan", "Move", "vec4 tr(vec2 u){ float e=ease(t), k=(1.0-abs(t*2.0-1.0))*0.22; vec4 s=vec4(0); for(int i=0;i<24;i++){ float x=u.x+e*2.0+k*(float(i)/23.0-0.5); vec2 q=mirrorUv(vec2(x,u.y)); s+=e<0.5?texture(ta,q):texture(tb,q); } return s/24.0; }"},
        {"zoomin", "Zoom in", "Move", "vec4 tr(vec2 u){ float e=ease(t); vec4 a=A(0.5+(u-0.5)*(1.0-0.75*e)); vec4 b=B(0.5+(u-0.5)*(1.6-0.6*e)); return mix(a,b,smoothstep(0.35,0.75,t)); }"},
        {"crosszoom", "Cross zoom", "Move", "vec4 tr(vec2 u){ float k=(1.0-abs(t*2.0-1.0))*0.55; vec4 s=vec4(0); float j=rnd(u); for(int i=0;i<28;i++){ vec2 q=0.5+(u-0.5)*(1.0-k*(float(i)+j)/28.0); s+=mix(texture(ta,q),texture(tb,q),smoothstep(0.4,0.6,t)); } return s/28.0; }"},
        {"spin", "Spin", "Move", "vec4 tr(vec2 u){ float e=ease(t), a=e*PI*2.0, z=1.0+1.6*(1.0-abs(e*2.0-1.0)); vec2 q=(u-0.5)*vec2(asp,1.0)*z; q=mat2(cos(a),sin(a),-sin(a),cos(a))*q; q=q/vec2(asp,1.0)+0.5; return mix(A(q),B(q),smoothstep(0.45,0.55,e)); }"},
        {"flip", "Flip", "Move", "vec4 tr(vec2 u){ float a=ease(t)*PI, c=cos(a), s=sin(a), k=0.7; vec2 q=u-0.5; float d=c-q.x*s*k; if(abs(d)<0.001) return vec4(0); float X=q.x/d, z=1.0+X*s*k; if(z<0.05) return vec4(0); float Y=q.y*z; return c>0.0?A(vec2(0.5+X,0.5+Y)):B(vec2(0.5-X,0.5+Y)); }"},

        {"pixel", "Pixelate", "Stylish", "vec4 tr(vec2 u){ float k=1.0-abs(t*2.0-1.0); float n=mix(400.0,10.0,sqrt(k)); vec2 g=vec2(n*asp,n); vec2 q=k<0.02?u:(floor(u*g)+0.5)/g; return mix(A(q),B(q),smoothstep(0.4,0.6,t)); }"},
        {"ripple", "Ripple", "Stylish", "vec4 tr(vec2 u){ vec2 d=(u-0.5)*vec2(asp,1.0); float l=length(d), k=1.0-abs(t*2.0-1.0); vec2 q=u+d/max(l,0.001)/vec2(asp,1.0)*sin(l*34.0-t*18.0)*0.03*k; q=mirrorUv(q); return mix(texture(ta,q),texture(tb,q),smoothstep(0.2,0.8,t)); }"},
        {"glitch", "Glitch", "Stylish", "vec4 tr(vec2 u){ float s=floor(t*14.0), k=1.0-abs(t*2.0-1.0); float b=floor(u.y*(8.0+16.0*rnd(vec2(s,1.0)))); float h=(rnd(vec2(b,s))-0.5)*0.35*k*step(0.4,rnd(vec2(b,s+2.0))); vec2 q=mirrorUv(u+vec2(h,0)); float d=0.03*k; bool f=rnd(vec2(b,s+5.0))<t*1.4-0.2; vec4 g=f?texture(tb,q):texture(ta,q); vec4 r=f?texture(tb,q+vec2(d,0)):texture(ta,q+vec2(d,0)); vec4 l=f?texture(tb,q-vec2(d,0)):texture(ta,q-vec2(d,0)); return t>0.97?B(u):vec4(r.r,g.g,l.b,g.a); }"},
        {"burn", "Film burn", "Stylish", "vec4 tr(vec2 u){ float n=fbm(u*vec2(asp,1.0)*4.0)*0.8+0.1; float e=t*1.3-0.15; float m=smoothstep(n-0.01,n+0.01,e); vec4 c=mix(A(u),B(u),m); float g=smoothstep(0.13,0.0,abs(e-n))*(1.0-smoothstep(0.85,1.0,t))*smoothstep(0.0,0.1,t); return vec4(clamp(c.rgb+vec3(1.0,0.45,0.1)*g*1.3,0.0,1.0),max(c.a,g)); }"},
        {"leak", "Light leak", "Stylish", "vec4 tr(vec2 u){ float k=1.0-abs(t*2.0-1.0); vec4 c=mix(A(u),B(u),smoothstep(0.35,0.65,t)); float f=fbm(vec2(u.x*1.5-t*2.0,u.y+t))+0.3*(1.0-abs(u.x-t)*2.0); vec3 l=mix(vec3(1.0,0.3,0.12),vec3(1.0,0.85,0.5),f)*smoothstep(0.2,0.9,f)*k*1.7; float a=max(c.a,min(k*1.2,1.0)*smoothstep(0.2,0.9,f)); return vec4(1.0-(1.0-min(c.rgb,1.0))*(1.0-min(l,1.0)),a); }"},
        {"ink", "Ink", "Stylish", "vec4 tr(vec2 u){ vec2 q=(u-0.5)*vec2(asp,1.0); float d=length(q)*0.75+(fbm(q*5.0+t)-0.5)*0.55; return mix(B(u),A(u),smoothstep(t*1.35-0.2,t*1.35-0.17,d)); }"},
    };
    return list;
}

const EffectDef* effectById(const QString& id) {
    for (const auto& e : effects())
        if (e.id == id) return &e;
    return nullptr;
}
Effect makeEffect(const QString& id) {
    Effect e;
    e.id = id;
    if (const EffectDef* d = effectById(id))
        for (const auto& p : d->params) e.params << p.def;
    return e;
}
const TransitionDef* transitionById(const QString& id) {
    for (const auto& t : transitionDefs())
        if (t.id == id) return &t;
    return nullptr;
}

const QVector<QPair<QString, QString>>& blendModes() {
    static const QVector<QPair<QString, QString>> m{
        {"normal", "Normal"}, {"multiply", "Multiply"}, {"screen", "Screen"}, {"overlay", "Overlay"}, {"add", "Add"},
        {"darken", "Darken"}, {"lighten", "Lighten"}, {"softlight", "Soft light"}, {"hardlight", "Hard light"},
        {"difference", "Difference"}};
    return m;
}

const QVector<TitlePreset>& titlePresets() {
    static const QVector<TitlePreset> list = [] {
        QVector<TitlePreset> v;
        auto add = [&](const QString& name, const QString& cat, const std::function<void(Clip&)>& f) {
            Clip c;
            c.kind = ClipKind::Title;
            c.name = name;
            c.animIn = c.animOut = AnimFade;
            f(c);
            v.append({name, cat, c});
        };
        add("Basic title", "Titles", [](Clip& c) { c.text.text = "Your title here"; });
        add("Big opener", "Titles", [](Clip& c) {
            c.text.text = "BIG OPENER"; c.text.font = "Arial Black"; c.text.size = 170; c.text.bold = false;
            c.text.letterSpacing = 6; c.animIn = AnimZoom; });
        add("Elegant", "Titles", [](Clip& c) {
            c.text.text = "A Quiet Morning"; c.text.font = "Georgia"; c.text.bold = false; c.text.italic = true;
            c.text.size = 120; c.animIn = AnimFade; c.animDur = 30; });
        add("Wide", "Titles", [](Clip& c) {
            c.text.text = "WIDE SPACING"; c.text.font = "Segoe UI Light"; c.text.bold = false; c.text.size = 84;
            c.text.letterSpacing = 28; c.animDur = 25; });
        add("Outline", "Titles", [](Clip& c) {
            c.text.text = "OUTLINE"; c.text.font = "Impact"; c.text.bold = false; c.text.size = 180; c.text.outlineW = 7;
            c.text.color = QColor("#ffd23f"); c.animIn = AnimPop; });
        add("Neon", "Titles", [](Clip& c) {
            c.text.text = "neon nights"; c.text.size = 130; c.text.color = QColor("#ffe9fb"); c.text.outline = QColor("#ff2fb3");
            c.text.outlineW = 5; c.effects << makeEffect("glow"); c.effects[0].params = {100, 15}; });
        add("Typewriter", "Titles", [](Clip& c) {
            c.text.text = "It was a dark night..."; c.text.font = "Consolas"; c.text.bold = false; c.text.size = 72;
            c.animIn = AnimTypewriter; c.animDur = 60; c.animOut = AnimNone; });
        add("Pop", "Titles", [](Clip& c) {
            c.text.text = "Wow!"; c.text.font = "Comic Sans MS"; c.text.size = 190; c.text.color = QColor("#ff5a5f");
            c.text.outline = Qt::white; c.text.outlineW = 10; c.animIn = AnimPop; c.animDur = 12; });
        add("Lower third", "Lower thirds", [](Clip& c) {
            c.text.text = "Full Name\nWhat they do"; c.text.size = 54; c.text.align = 0; c.text.bg = QColor("#14161a");
            c.text.bgOpacity = 0.75; c.text.shadow = false; c.x = Anim(-0.29); c.y = Anim(0.33); c.animIn = c.animOut = AnimSlideRight; });
        add("Colour tag", "Lower thirds", [](Clip& c) {
            c.text.text = "LOCATION"; c.text.size = 52; c.text.bg = QColor("#ff7a45"); c.text.bgOpacity = 1; c.text.shadow = false;
            c.text.letterSpacing = 5; c.x = Anim(-0.33); c.y = Anim(0.36); c.animIn = c.animOut = AnimSlideUp; });
        add("Subtitle", "Subtitles", [](Clip& c) {
            c.text.text = "Subtitle text"; c.text.size = 54; c.text.outlineW = 4; c.y = Anim(0.38); c.animIn = c.animOut = AnimNone; });
        add("Boxed subtitle", "Subtitles", [](Clip& c) {
            c.text.text = "Subtitle text"; c.text.size = 48; c.text.bold = false; c.text.bgOpacity = 0.65; c.text.shadow = false;
            c.y = Anim(0.38); c.animIn = c.animOut = AnimNone; });
        add("Rolling credits", "Credits", [](Clip& c) {
            c.text.text = "Directed by\nYour Name\n\nEdited by\nYour Name\n\nMusic\nArtist Name\n\nThanks for watching";
            c.text.size = 60; c.text.bold = false; c.text.lineSpacing = 1.25; c.animIn = AnimRollCredits; c.animOut = AnimNone; });
        return v;
    }();
    return list;
}

}  // namespace rc
