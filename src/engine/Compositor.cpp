#include "engine/Compositor.h"
#include "engine/Catalog.h"
#include "engine/MediaProbe.h"
#include "engine/TextRenderer.h"
#include "engine/VideoReader.h"
#include <QCache>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QHash>
#include <QJsonDocument>
#include <QMutex>
#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QThreadPool>
#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>

#ifndef GL_BGRA
#define GL_BGRA 0x80E1
#endif
#ifndef GL_R16
#define GL_R16 0x822A
#endif
#ifndef GL_RG16
#define GL_RG16 0x822C
#endif

namespace rc {

// ---------------------------------------------------------------- geometry shared with the UI
Placement placeClip(const Clip& c, double f, QSizeF canvas, QSizeF natural) {
    Placement p;
    p.center = {(0.5 + c.x.at(f)) * canvas.width(), (0.5 + c.y.at(f)) * canvas.height()};
    p.rot = c.rot.at(f);
    double s = std::max(0.0, c.scale.at(f));
    double w = std::max(1.0, natural.width()), h = std::max(1.0, natural.height());
    if (c.kind == ClipKind::Color) {
        p.size = canvas * s;
    } else if (!c.fromMedia()) {
        p.size = QSizeF(w, h) * (canvas.height() / 1080.0) * s;
    } else if (c.fit == 2) {
        p.size = canvas * s;
    } else {
        double kx = canvas.width() / w, ky = canvas.height() / h;
        p.size = QSizeF(w, h) * (c.fit == 1 ? std::max(kx, ky) : std::min(kx, ky)) * s;
    }
    return p;
}

static QByteArray generatedKey(const Clip& c) {
    Clip k;     // only what changes the drawing
    k.kind = c.kind;
    k.text = c.text;
    k.shape = c.shape;
    return QCryptographicHash::hash(QJsonDocument(clipToJson(k)).toJson(QJsonDocument::Compact), QCryptographicHash::Md5);
}

QSizeF naturalSize(const Project& p, const Clip& c) {
    if (c.kind == ClipKind::Color) return {p.width * 1.0, p.height * 1.0};
    if (!c.fromMedia()) {
        static QMutex mx;
        static QCache<QByteArray, QSizeF> cache(500);
        QByteArray key = generatedKey(c);
        QMutexLocker l(&mx);
        if (auto* s = cache.object(key)) return *s;
        QSizeF s = QSizeF(renderGenerated(c, 0.5).size()) / 0.5;
        cache.insert(key, new QSizeF(s));
        return s;
    }
    const MediaItem* m = p.mediaById(c.mediaId);
    double w = m && m->width > 0 ? m->width : p.width, h = m && m->height > 0 ? m->height : p.height;
    return {w * std::max(0.01, 1 - c.crop.l - c.crop.r), h * std::max(0.01, 1 - c.crop.t - c.crop.b)};
}

// ---------------------------------------------------------------- shaders
static const char* kQuadVs = R"(#version 330 core
uniform vec2 center, halfSize, canvas; uniform float rot;
out vec2 uv;
void main(){
  vec2 q = vec2(gl_VertexID & 1, gl_VertexID >> 1);
  uv = q;
  vec2 d = (q*2.0-1.0)*halfSize;
  d = vec2(d.x*cos(rot)-d.y*sin(rot), d.x*sin(rot)+d.y*cos(rot));
  gl_Position = vec4((center+d)/canvas*2.0-1.0, 0.0, 1.0);
})";
static const char* kFullVs = R"(#version 330 core
out vec2 uv;
void main(){ vec2 q = vec2(gl_VertexID & 1, gl_VertexID >> 1); uv = q; gl_Position = vec4(q*2.0-1.0, 0.0, 1.0); })";

// Decoded planes -> premultiplied RGB, with rotation, crop, HDR to SDR and chroma key.
static const char* kSourceFs = R"(#version 330 core
in vec2 uv; out vec4 o;
uniform sampler2D py, pu, pv;
uniform int mode;            // 0 rgba (premultiplied), 1 planar yuv, 2 interleaved chroma, 3 rgba straight
uniform float depthScale; uniform bool fullRange; uniform int matrix;   // 0 601, 1 709, 2 2020
uniform int hdr;             // 0 no, 1 PQ, 2 HLG
uniform int rot; uniform vec4 crop;    // l t r b
uniform bool key; uniform vec3 keyColor; uniform float keySim, keySmooth, keySpill;
vec3 toRgb(vec3 c){
  c = fullRange ? vec3(c.x, c.yz-128.0/255.0) : vec3((c.x-16.0/255.0)*255.0/219.0, (c.yz-128.0/255.0)*255.0/224.0);
  vec2 k = matrix==0 ? vec2(0.299,0.114) : matrix==1 ? vec2(0.2126,0.0722) : vec2(0.2627,0.0593);
  float r = c.x + 2.0*(1.0-k.x)*c.z, b = c.x + 2.0*(1.0-k.y)*c.y;
  return vec3(r, (c.x-k.x*r-k.y*b)/(1.0-k.x-k.y), b);
}
vec3 tonemap(vec3 e){
  vec3 l;
  if(hdr==1){ vec3 p = pow(max(e,0.0), vec3(1.0/78.84375)); l = pow(max(p-0.8359375,0.0)/(18.8515625-18.6875*p), vec3(1.0/0.1593017578125))*10000.0/203.0; }
  else { l = mix(e*e/3.0, (exp((e-0.55991073)/0.17883277)+0.28466892)/12.0, step(0.5,e)); float y = dot(l,vec3(0.2627,0.678,0.0593)); l *= pow(max(y,1e-5),0.2)*1000.0/203.0; }
  l = mat3(1.6605,-0.1246,-0.0182, -0.5876,1.1329,-0.1006, -0.0728,-0.0083,1.1187)*l;   // BT.2020 -> BT.709
  l = max(l,0.0);
  float m = max(max(l.r,l.g),l.b), w = 1000.0/203.0;
  if(m>0.0001){ float t = m*(1.0+m/(w*w))/(1.0+m); l *= t/m*1.25; }                     // extended Reinhard on the peak
  return pow(clamp(l,0.0,1.0), vec3(1.0/2.2));
}
void main(){
  vec2 u = mix(crop.xy, 1.0-crop.zw, uv);
  if(rot==90) u = vec2(u.y, 1.0-u.x); else if(rot==180) u = 1.0-u; else if(rot==270) u = vec2(1.0-u.y, u.x);
  vec4 c;
  if(mode==0) c = texture(py,u);
  else if(mode==3){ c = texture(py,u); c.rgb *= c.a; }
  else {
    vec3 yuv = mode==1 ? vec3(texture(py,u).r, texture(pu,u).r, texture(pv,u).r) : vec3(texture(py,u).r, texture(pu,u).rg);
    vec3 rgb = toRgb(yuv*depthScale);
    c = vec4(hdr>0 ? tonemap(rgb) : clamp(rgb,0.0,1.0), 1.0);
  }
  if(key && c.a>0.0){
    vec3 s = c.rgb/c.a;
    mat3 m = mat3(0.2126,-0.1146,0.5, 0.7152,-0.3854,-0.4542, 0.0722,0.5,-0.0458);   // to Y Cb Cr
    vec2 a = (m*s).yz, k = (m*keyColor).yz;
    float d = distance(a,k), al = smoothstep(keySim, keySim+max(keySmooth,0.001), d);
    // Spill: pull what is left of the key hue out of the edges.
    vec2 kn = normalize(k+vec2(1e-5)); float sp = max(0.0, dot(a,kn));
    vec3 ycc = m*s; ycc.yz -= kn*sp*keySpill;
    s = vec3(ycc.x+1.5748*ycc.z, ycc.x-0.1873*ycc.y-0.4681*ycc.z, ycc.x+1.8556*ycc.y);
    c = vec4(clamp(s,0.0,1.0)*c.a*al, c.a*al);
  }
  o = c;
})";

static const char* kAdjustFs = R"(#version 330 core
in vec2 uv; out vec4 o;
uniform sampler2D tex; uniform vec2 res; uniform float a[12];
float lum(vec3 c){ return dot(c, vec3(0.2126,0.7152,0.0722)); }
void main(){
  vec4 s = texture(tex,uv);
  if(s.a<=0.0){ o = s; return; }
  vec3 c = s.rgb/s.a;
  if(a[10]!=0.0){
    vec2 d = 1.2/vec2(1080.0*res.x/res.y,1080.0);
    vec4 n = texture(tex,uv+vec2(d.x,0))+texture(tex,uv-vec2(d.x,0))+texture(tex,uv+vec2(0,d.y))+texture(tex,uv-vec2(0,d.y));
    if(n.a>0.0) c = clamp(c+(c-n.rgb/n.a)*a[10]*0.018, 0.0, 1.0);
  }
  c *= pow(2.0, a[0]*0.02);                                              // exposure, +-2 stops
  c += a[1]*0.003;                                                       // brightness
  c = (c-0.5)*(a[2]>=0.0 ? 1.0+a[2]*0.012 : 1.0+a[2]*0.008)+0.5;          // contrast
  float l = clamp(lum(c),0.0,1.0);
  c += a[7]*0.0035*smoothstep(0.35,1.0,l)*(a[7]>0.0?(1.05-l)*1.6:1.0);    // highlights
  c += a[8]*0.0035*(1.0-smoothstep(0.0,0.6,l))*(a[8]<0.0?(l+0.05)*2.2:1.0); // shadows
  c *= vec3(1.0+a[5]*0.0026, 1.0+a[5]*0.0003, 1.0-a[5]*0.0028);           // temperature
  c *= vec3(1.0+a[6]*0.0012, 1.0-a[6]*0.0018, 1.0+a[6]*0.0012);           // tint
  if(a[9]!=0.0){                                                          // hue: turn around the grey axis
    float h = radians(a[9]*1.8), cs = cos(h), sn = sin(h); vec3 k = vec3(0.57735);
    c = c*cs+cross(k,c)*sn+k*dot(k,c)*(1.0-cs);
  }
  l = lum(c);
  float sat = max(max(c.r,c.g),c.b)-min(min(c.r,c.g),c.b);
  c = mix(vec3(l), c, 1.0+a[3]*0.01*(a[3]>0.0?1.3:1.0));                  // saturation
  c = mix(vec3(l), c, 1.0+a[4]*0.01*(1.0-clamp(sat,0.0,1.0)));            // vibrance
  if(a[11]!=0.0){ vec2 v = uv-0.5; float k = smoothstep(0.12,0.62,dot(v,v)*1.35+0.05); c = a[11]>0.0 ? c*(1.0-k*a[11]*0.011) : mix(c,vec3(1.0),-k*a[11]*0.01); }
  o = vec4(clamp(c,0.0,1.0)*s.a, s.a);
})";

static const char* kBlurFs = R"(#version 330 core
in vec2 uv; out vec4 o; uniform sampler2D tex; uniform vec2 dir; uniform float sigma;
void main(){
  vec4 s = texture(tex,uv); float w = 1.0;
  for(int i=1;i<=24;i++){ float k = exp(-0.5*float(i*i)/(sigma*sigma)); if(k<0.004) break; s += (texture(tex,uv+dir*float(i))+texture(tex,uv-dir*float(i)))*k; w += 2.0*k; }
  o = s/w;
})";
static const char* kCopyFs = "#version 330 core\nin vec2 uv; out vec4 o; uniform sampler2D tex; void main(){ o = texture(tex,uv); }";

// The clip's finished picture onto the canvas: opacity, flips, mask, smooth edges.
static const char* kDrawFs = R"(#version 330 core
in vec2 uv; out vec4 o;
uniform sampler2D tex; uniform float opacity, dim; uniform vec2 flip, sizePx;
uniform int maskType; uniform vec4 mask; uniform float feather, maskRot; uniform bool maskInvert;
void main(){
  vec2 u = mix(uv, 1.0-uv, flip);
  vec4 c = texture(tex,u);
  vec2 e = min(uv, 1.0-uv)/max(fwidth(uv), vec2(1e-6));
  float a = opacity*clamp(min(e.x,e.y)+0.5, 0.0, 1.0);
  if(maskType>0){
    vec2 q = (uv-0.5-mask.xy)*sizePx/sizePx.y;
    q = vec2(q.x*cos(maskRot)+q.y*sin(maskRot), -q.x*sin(maskRot)+q.y*cos(maskRot));
    vec2 h = max(mask.zw*0.5*vec2(sizePx.x/sizePx.y,1.0), vec2(0.0005));
    float d;
    if(maskType==1){ vec2 b = abs(q)-h; d = length(max(b,0.0))+min(max(b.x,b.y),0.0); }
    else if(maskType==2){ float k = length(q/h); d = (k-1.0)*min(h.x,h.y); }
    else d = abs(q.y)-h.y;
    float f = max(feather*0.5, 1.0/sizePx.y);
    float m = 1.0-smoothstep(-f, f, d);
    a *= maskInvert ? 1.0-m : m;
  }
  o = vec4(c.rgb*dim, c.a)*a;
})";

static const char* kBlendFs = R"(#version 330 core
in vec2 uv; out vec4 o; uniform sampler2D dst, src; uniform int mode; uniform float opacity;
vec3 soft(vec3 b, vec3 s){ return mix(2.0*b*s+b*b*(1.0-2.0*s), sqrt(b)*(2.0*s-1.0)+2.0*b*(1.0-s), step(0.5,s)); }
void main(){
  vec4 d = texture(dst,uv), s = texture(src,uv)*opacity;
  vec3 b = d.a>0.0 ? d.rgb/d.a : vec3(0), c = s.a>0.0 ? s.rgb/s.a : vec3(0), r = c;
  if(mode==1) r = b*c;
  else if(mode==2) r = 1.0-(1.0-b)*(1.0-c);
  else if(mode==3) r = mix(2.0*b*c, 1.0-2.0*(1.0-b)*(1.0-c), step(0.5,b));
  else if(mode==4) r = min(b+c, 1.0);
  else if(mode==5) r = min(b,c);
  else if(mode==6) r = max(b,c);
  else if(mode==7) r = soft(b,c);
  else if(mode==8) r = mix(2.0*b*c, 1.0-2.0*(1.0-b)*(1.0-c), step(0.5,c));
  else if(mode==9) r = abs(b-c);
  r = mix(c, r, d.a);
  o = vec4(r*s.a + d.rgb*(1.0-s.a), s.a+d.a*(1.0-s.a));
})";

// ---------------------------------------------------------------- implementation
struct Compositor::Impl : protected QOpenGLExtraFunctions {
    struct Tex { GLuint tex = 0, fbo = 0; int w = 0, h = 0; bool half = false, busy = false; };
    // Borrowed render target; goes back to the pool by itself.
    using Target = std::shared_ptr<Tex>;

    struct Source {                 // one clip's decoder and its uploaded planes
        QString path;
        std::shared_ptr<VideoReader> reader;
        std::shared_ptr<std::mutex> mx = std::make_shared<std::mutex>();
        bool opened = false, failed = false;
        ff::FramePtr last;
        GLuint planes[3] = {};
        int mode = 0;
        quint64 used = 0;
    };
    struct Still { GLuint tex = 0; QSize size; quint64 used = 0; };

    std::shared_ptr<QOffscreenSurface> surface;
    std::unique_ptr<QOpenGLContext> ctx;
    GLuint vao = 0;
    std::vector<std::unique_ptr<Tex>> pool;
    QHash<QString, GLuint> programs;
    QHash<GLuint, QHash<QByteArray, GLint>> locs;
    QStringList errors;
    std::map<int, std::shared_ptr<Source>> sources;
    QHash<QString, Still> stills;               // files and generated pictures
    QHash<QString, QImage> memory;
    QThreadPool workers;
    quint64 tick = 0;
    GLuint cur = 0;                             // program in use
    int maxTex = 8192;

    bool init(std::shared_ptr<QOffscreenSurface> s, QString* error) {
        surface = std::move(s);
        ctx = std::make_unique<QOpenGLContext>();
        ctx->setFormat(surface->requestedFormat());
        if (!ctx->create() || !ctx->makeCurrent(surface.get())) {
            if (error) *error = "OpenGL could not be started. Please update your graphics driver.";
            ctx.reset();
            return false;
        }
        if (ctx->format().version() < qMakePair(3, 3)) {
            if (error) *error = "This graphics card or driver is too old: OpenGL 3.3 is needed.";
            ctx->doneCurrent();
            ctx.reset();
            return false;
        }
        initializeOpenGLFunctions();
        glGenVertexArrays(1, &vao);
        glBindVertexArray(vao);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_DITHER);
        GLint m = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &m);
        if (m > 0) maxTex = std::min(m, 16384);
        workers.setMaxThreadCount(2);
        return true;
    }
    ~Impl() {
        workers.waitForDone();
        if (!ctx) return;
        ctx->makeCurrent(surface.get());
        for (auto& s : sources) dropSource(*s.second);
        for (auto& s : stills) glDeleteTextures(1, &s.tex);
        for (auto& t : pool) { glDeleteFramebuffers(1, &t->fbo); glDeleteTextures(1, &t->tex); }
        for (GLuint p : programs) glDeleteProgram(p);
        glDeleteVertexArrays(1, &vao);
        ctx->doneCurrent();
    }

    // ---- programs
    GLuint program(const QString& name, const char* vs, const QByteArray& fs) {
        auto it = programs.find(name);
        if (it != programs.end()) return *it;
        auto compile = [&](GLenum type, const QByteArray& src) {
            GLuint s = glCreateShader(type);
            const char* c = src.constData();
            glShaderSource(s, 1, &c, nullptr);
            glCompileShader(s);
            GLint ok = 0;
            glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
            if (!ok) {
                char log[2048] = {};
                glGetShaderInfoLog(s, sizeof log, nullptr, log);
                errors << name + ": " + QString::fromUtf8(log);
            }
            return s;
        };
        GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs), p = glCreateProgram();
        glAttachShader(p, v);
        glAttachShader(p, f);
        glLinkProgram(p);
        glDeleteShader(v);
        glDeleteShader(f);
        GLint ok = 0;
        glGetProgramiv(p, GL_LINK_STATUS, &ok);
        if (!ok) {
            glDeleteProgram(p);
            p = 0;                  // callers fall back to "no effect"
        }
        programs.insert(name, p);
        return p;
    }
    bool use(GLuint p) {
        cur = p;
        if (p) glUseProgram(p);
        return p != 0;
    }
    GLint loc(const char* n) {
        auto& h = locs[cur];
        QByteArray k(n);
        auto it = h.find(k);
        if (it == h.end()) it = h.insert(k, glGetUniformLocation(cur, n));
        return *it;
    }
    void u1i(const char* n, int v) { glUniform1i(loc(n), v); }
    void u1f(const char* n, double v) { glUniform1f(loc(n), float(v)); }
    void u2f(const char* n, double a, double b) { glUniform2f(loc(n), float(a), float(b)); }
    void u4f(const char* n, double a, double b, double c, double d) { glUniform4f(loc(n), float(a), float(b), float(c), float(d)); }
    void bind(int unit, GLuint t) { glActiveTexture(GLenum(GL_TEXTURE0 + unit)); glBindTexture(GL_TEXTURE_2D, t); }

    // ---- targets
    Target target(int w, int h, bool half = true) {
        w = std::clamp(w, 1, maxTex);
        h = std::clamp(h, 1, maxTex);
        Tex* t = nullptr;
        for (auto& p : pool)
            if (!p->busy && p->w == w && p->h == h && p->half == half) { t = p.get(); break; }
        if (!t) {
            // Sizes change with zooming and quality: don't let old ones pile up.
            if (pool.size() > 40) {
                for (size_t i = 0; i < pool.size();)
                    if (!pool[i]->busy) {
                        glDeleteFramebuffers(1, &pool[i]->fbo);
                        glDeleteTextures(1, &pool[i]->tex);
                        pool.erase(pool.begin() + qptrdiff(i));
                    } else ++i;
            }
            pool.push_back(std::make_unique<Tex>());
            t = pool.back().get();
            t->w = w;
            t->h = h;
            t->half = half;
            glGenTextures(1, &t->tex);
            bind(0, t->tex);
            glTexImage2D(GL_TEXTURE_2D, 0, half ? GL_RGBA16F : GL_RGBA8, w, h, 0, GL_RGBA, half ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE, nullptr);
            glGenFramebuffers(1, &t->fbo);
            glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->tex, 0);
        }
        t->busy = true;
        bind(0, t->tex);
        filter(GL_LINEAR, GL_LINEAR);
        return Target(t, [](Tex* x) { x->busy = false; });
    }
    void filter(GLint min, GLint mag) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    void into(const Target& t, bool blend = false) {
        glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
        glViewport(0, 0, t->w, t->h);
        if (blend) { glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); }
        else glDisable(GL_BLEND);
    }
    void clear(const Target& t, double r, double g, double b, double a) {
        into(t);
        glClearColor(float(r), float(g), float(b), float(a));
        glClear(GL_COLOR_BUFFER_BIT);
    }
    void quad() { glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); }

    // ---- sources
    void dropSource(Source& s) {
        for (GLuint& p : s.planes)
            if (p) { glDeleteTextures(1, &p); p = 0; }
    }
    static bool ensureOpen(Source& s) {     // with s.mx held
        if (!s.opened && !s.failed) {
            auto r = std::make_shared<VideoReader>();
            if (r->open(s.path, std::clamp(int(std::thread::hardware_concurrency()) / 2, 2, 8))) { s.reader = r; s.opened = true; }
            else s.failed = true;
        }
        return s.opened;
    }
    std::shared_ptr<Source> sourceFor(const Project& p, const Clip& c, const MediaItem& m) {
        auto it = sources.find(c.id);
        if (it != sources.end() && it->second->path == m.path) return it->second;
        if (it != sources.end()) { dropSource(*it->second); sources.erase(it); }
        // A clip that simply carries on where the one before it stopped (a plain split) takes over
        // that decoder, so cuts inside one recording cost nothing.
        int ti = p.trackOf(c.id);
        if (ti >= 0 && !c.transIn.valid())
            if (const Clip* prev = p.previousTouching(p.tracks[ti], c))
                if (continues(p, *prev, c)) {
                    auto pi = sources.find(prev->id);
                    if (pi != sources.end() && pi->second->path == m.path) {
                        auto s = pi->second;
                        sources.erase(pi);
                        sources[c.id] = s;
                        return s;
                    }
                }
        auto s = std::make_shared<Source>();
        s->path = m.path;
        sources[c.id] = s;
        return s;
    }
    static bool continues(const Project& p, const Clip& a, const Clip& b) {
        return a.kind == ClipKind::Video && a.mediaId == b.mediaId && !a.reverse && !b.reverse && !a.freeze && !b.freeze &&
               std::abs(a.sourceTime(double(a.dur), p.fps()) - b.in) < 0.5;
    }
    void prewarm(const Project& p, qint64 frame) {
        qint64 soon = frame + qint64(p.fps() * 1.5);
        for (const auto& t : p.tracks) {
            if (t.kind != TrackKind::Video || t.hidden) continue;
            for (const auto& c : t.clips) {
                qint64 a = c.start - c.transIn.dur;
                if (c.kind != ClipKind::Video || a <= frame || a > soon || sources.count(c.id)) continue;
                const MediaItem* m = p.mediaById(c.mediaId);
                const Clip* prev = p.previousTouching(t, c);
                if (!m || m->missing || (prev && !c.transIn.valid() && continues(p, *prev, c))) continue;
                auto s = sourceFor(p, c, *m);
                s->used = tick;
                double at = c.sourceTime(c.transIn.valid() && prev ? -c.transIn.dur / 2 : 0, p.fps());
                bool back = c.reverse;
                workers.start([s, at, back] {
                    std::lock_guard l(*s->mx);
                    if (ensureOpen(*s)) s->reader->frameAt(at, back);
                });
            }
        }
    }

    void plane(GLuint& t, int w, int h, GLint internal, GLenum fmt, GLenum type, int rowPixels, const void* data, bool mip) {
        if (!t) glGenTextures(1, &t);
        bind(0, t);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, rowPixels);
        glTexImage2D(GL_TEXTURE_2D, 0, internal, w, h, 0, fmt, type, data);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        filter(mip ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR, GL_LINEAR);
        if (mip) glGenerateMipmap(GL_TEXTURE_2D);
    }
    // Uploads a frame and sets the source shader's format uniforms.
    bool uploadFrame(Source& s, const ff::FramePtr& f, bool mip) {
        const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(AVPixelFormat(f->format));
        if (!d) return false;
        bool yuv = d->nb_components == 3 && (d->flags & AV_PIX_FMT_FLAG_PLANAR) &&
                   !(d->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_HWACCEL | AV_PIX_FMT_FLAG_BE | AV_PIX_FMT_FLAG_ALPHA | AV_PIX_FMT_FLAG_FLOAT)) &&
                   f->linesize[0] > 0 && f->linesize[1] > 0;
        int bytes = yuv && d->comp[0].depth > 8 ? 2 : 1;
        if (yuv && s.last != f) {
            int cw = AV_CEIL_RSHIFT(f->width, d->log2_chroma_w), ch = AV_CEIL_RSHIFT(f->height, d->log2_chroma_h);
            GLenum type = bytes == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_BYTE;
            GLint r = bytes == 2 ? GL_R16 : GL_R8, rg = bytes == 2 ? GL_RG16 : GL_RG8;
            plane(s.planes[0], f->width, f->height, r, GL_RED, type, f->linesize[0] / bytes, f->data[0], mip);
            if (d->comp[1].plane == d->comp[2].plane) {
                plane(s.planes[1], cw, ch, rg, GL_RG, type, f->linesize[1] / bytes / 2, f->data[1], mip);
                s.mode = 2;
            } else {
                plane(s.planes[1], cw, ch, r, GL_RED, type, f->linesize[1] / bytes, f->data[1], mip);
                plane(s.planes[2], cw, ch, r, GL_RED, type, f->linesize[2] / bytes, f->data[2], mip);
                s.mode = 1;
            }
        } else if (!yuv && s.last != f) {
            // Anything unusual (GIF palettes, RGB, video with alpha) goes through FFmpeg's converter.
            ff::Ptr<SwsContext> sws(sws_getContext(f->width, f->height, AVPixelFormat(f->format), f->width, f->height,
                                                   AV_PIX_FMT_RGBA, SWS_BILINEAR | SWS_ACCURATE_RND, nullptr, nullptr, nullptr));
            if (!sws) return false;
            QImage img(f->width, f->height, QImage::Format_RGBA8888);
            uint8_t* dst[4] = {img.bits()};
            int stride[4] = {int(img.bytesPerLine())};
            sws_scale(sws.get(), f->data, f->linesize, 0, f->height, dst, stride);
            plane(s.planes[0], img.width(), img.height(), GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, 0, img.constBits(), mip);
            s.mode = 3;
        }
        s.last = f;
        u1i("mode", s.mode);
        if (yuv) {
            int depth = d->comp[0].depth, shift = d->comp[0].shift;
            u1f("depthScale", bytes == 1 ? 1.0 : 65535.0 / double(((1 << depth) - 1) << shift));
            u1i("fullRange", f->color_range == AVCOL_RANGE_JPEG || f->format == AV_PIX_FMT_YUVJ420P || f->format == AV_PIX_FMT_YUVJ422P || f->format == AV_PIX_FMT_YUVJ444P);
            int m = f->colorspace == AVCOL_SPC_BT709 ? 1 : f->colorspace == AVCOL_SPC_BT2020_NCL || f->colorspace == AVCOL_SPC_BT2020_CL ? 2
                  : f->colorspace == AVCOL_SPC_UNSPECIFIED ? (f->height >= 720 ? 1 : 0) : 0;
            u1i("matrix", m);
            u1i("hdr", f->color_trc == AVCOL_TRC_SMPTE2084 ? 1 : f->color_trc == AVCOL_TRC_ARIB_STD_B67 ? 2 : 0);
        } else {
            u1i("hdr", 0);
        }
        return true;
    }

    const Still* still(const QString& key, const std::function<QImage()>& make) {
        auto it = stills.find(key);
        if (it == stills.end()) {
            QImage img = make();
            Still s;
            if (!img.isNull()) {
                img = img.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
                if (std::max(img.width(), img.height()) > maxTex) img = img.scaled(maxTex, maxTex, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                s.size = img.size();
                plane(s.tex, img.width(), img.height(), GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, int(img.bytesPerLine() / 4), img.constBits(), true);
            }
            it = stills.insert(key, s);
        }
        it->used = tick;
        return it->tex ? &*it : nullptr;
    }

    // The clip's own picture (cropped, keyed) at the size it is needed. Null when unavailable.
    Target sourceStage(const Project& p, const Clip& c, double local, QSize want, const AnimState& anim, double canvasH, double scaleNow) {
        GLuint prog = program("source", kFullVs, kSourceFs);
        const Still* st = nullptr;
        std::shared_ptr<Source> src;
        ff::FramePtr frame;
        int rot = 0;
        QSizeF native;
        if (c.kind == ClipKind::Video) {
            const MediaItem* m = p.mediaById(c.mediaId);
            if (!m || m->missing) return missing(want);
            src = sourceFor(p, c, *m);
            src->used = tick;
            std::lock_guard l(*src->mx);
            if (!ensureOpen(*src)) return missing(want);
            frame = src->reader->frameAt(c.sourceTime(local, p.fps()), c.reverse);
            if (!frame) return missing(want);
            rot = src->reader->rotation();
            native = QSizeF(m->width, m->height);
        } else if (c.kind == ClipKind::Image) {
            const MediaItem* m = p.mediaById(c.mediaId);
            if (!m) return missing(want);
            QString path = m->path;
            st = still(path, [&] { return memory.contains(path) ? memory.value(path) : loadStill(path, std::min(maxTex, 8192)); });
            if (!st) return missing(want);
            native = st->size;
        } else {
            // Titles and shapes are redrawn sharper when enlarged, in steps so animating stays cheap.
            double k = canvasH / 1080.0 * std::pow(2.0, std::ceil(std::log2(std::clamp(scaleNow, 0.25, 6.0)) - 0.01));
            QString key = QString("gen:%1:%2:%3").arg(QString::fromLatin1(generatedKey(c).toHex())).arg(k, 0, 'f', 3).arg(anim.chars);
            st = still(key, [&] { return renderGenerated(c, k, anim.chars); });
            if (!st) return nullptr;
            native = st->size;
        }
        double cw = std::max(0.01, 1 - c.crop.l - c.crop.r), ch = std::max(0.01, 1 - c.crop.t - c.crop.b);
        if (!c.fromMedia()) cw = ch = 1;
        native = QSizeF(native.width() * cw, native.height() * ch);
        // Work at the size it appears, never larger than the original.
        int w = std::max(2, int(std::ceil(std::min<double>(want.width(), native.width()))));
        int h = std::max(2, int(std::ceil(std::min<double>(want.height(), native.height()))));
        w = std::min(w, maxTex / 2);
        h = std::min(h, maxTex / 2);
        bool mip = native.width() > w * 1.7 || native.height() > h * 1.7;

        Target t = target(w, h);
        if (!use(prog)) return t;
        if (st) {
            u1i("mode", 0);
            u1i("hdr", 0);
        } else {
            // One decoder can serve frames at different zooms; the mipmaps must exist when wanted.
            if (mip && src->last == frame) { src->last = nullptr; }
            if (!uploadFrame(*src, frame, mip)) return missing(want);
        }
        into(t);
        bind(0, st ? st->tex : src->planes[0]);
        bind(1, st ? st->tex : src->planes[1]);
        bind(2, st ? st->tex : src->planes[2] ? src->planes[2] : src->planes[1]);
        u1i("py", 0); u1i("pu", 1); u1i("pv", 2);
        u1i("rot", rot);
        if (c.fromMedia()) u4f("crop", c.crop.l, c.crop.t, c.crop.r, c.crop.b);
        else u4f("crop", 0, 0, 0, 0);
        u1i("key", c.chroma.on && c.fromMedia());
        glUniform3f(loc("keyColor"), float(c.chroma.color.redF()), float(c.chroma.color.greenF()), float(c.chroma.color.blueF()));
        u1f("keySim", c.chroma.similarity * 0.005);
        u1f("keySmooth", c.chroma.smooth * 0.004);
        u1f("keySpill", c.chroma.spill * 0.01);
        quad();
        return t;
    }
    Target missing(QSize want) {    // striped card in place of footage that can't be read
        const Still* s = still("missing", [] {
            QImage img(640, 360, QImage::Format_ARGB32_Premultiplied);
            img.fill(QColor("#3a1518"));
            QPainter q(&img);
            q.setRenderHint(QPainter::Antialiasing);
            q.setPen(QPen(QColor("#5a2024"), 22));
            for (int x = -400; x < 700; x += 70) q.drawLine(x, 380, x + 400, -20);
            QFont f("Segoe UI");
            f.setPixelSize(42);
            f.setBold(true);
            q.setFont(f);
            q.setPen(QColor("#ff9a9a"));
            q.drawText(img.rect(), Qt::AlignCenter, "Media offline");
            return img;
        });
        Target t = target(std::clamp(want.width(), 2, 1920), std::clamp(want.height(), 2, 1920));
        if (!s) return t;
        copy(s->tex, t);
        return t;
    }
    void copy(GLuint tex, const Target& t) {
        if (!use(program("copy", kFullVs, kCopyFs))) return;
        into(t);
        bind(0, tex);
        u1i("tex", 0);
        quad();
    }

    Target blur(const Target& in, double radius) {     // radius in pixels of `in`
        if (radius < 0.4) return in;
        Target t = in;
        double r = radius;
        while (r > 10 && t->w > 8 && t->h > 8) {       // halve until a small kernel is enough
            Target s = target(std::max(2, t->w / 2), std::max(2, t->h / 2));
            copy(t->tex, s);
            t = s;
            r /= 2;
        }
        for (int pass = 0; pass < 2; ++pass) {
            Target s = target(t->w, t->h);
            if (!use(program("gauss", kFullVs, kBlurFs))) return in;
            into(s);
            bind(0, t->tex);
            u1i("tex", 0);
            u2f("dir", pass ? 0 : 1.0 / t->w, pass ? 1.0 / t->h : 0);
            u1f("sigma", std::max(0.3, r * 0.5));
            quad();
            t = s;
        }
        if (t->w == in->w && t->h == in->h) return t;
        Target full = target(in->w, in->h);
        copy(t->tex, full);
        return full;
    }

    GLuint effectProgram(const EffectDef& e) {
        QByteArray fs = effectPrelude();
        if (e.look)
            fs += e.glsl + "\nvoid main(){ vec4 c=src(uv); if(c.a<=0.0){ o=c; return; } vec3 k=c.rgb/c.a; o=vec4(clamp(mix(k,look(k,uv),p[0]*0.01),0.0,1.0)*c.a,c.a); }";
        else
            fs += e.glsl + "\nvoid main(){ o = fx(uv); }";
        return program("fx:" + e.id, kFullVs, fs);
    }
    GLuint transitionProgram(const TransitionDef& t) {
        return program("tr:" + t.id, kFullVs, transitionPrelude() + t.glsl + "\nvoid main(){ o = clamp(tr(uv),0.0,1.0); }");
    }

    Target adjustStage(const Clip& c, Target t) {
        if (c.color.isDefault() || !use(program("adjust", kFullVs, kAdjustFs))) return t;
        const ColorAdj& a = c.color;
        float v[12] = {float(a.exposure), float(a.brightness), float(a.contrast), float(a.saturation), float(a.vibrance), float(a.temperature),
                       float(a.tint), float(a.highlights), float(a.shadows), float(a.hue), float(a.sharpen), float(a.vignette)};
        Target s = target(t->w, t->h);
        if (!use(program("adjust", kFullVs, kAdjustFs))) return t;
        into(s);
        bind(0, t->tex);
        u1i("tex", 0);
        u2f("res", t->w, t->h);
        glUniform1fv(loc("a"), 12, v);
        quad();
        return s;
    }
    Target effectStage(const Clip& c, Target t, double seconds) {
        for (const auto& e : c.effects) {
            const EffectDef* def = e.on ? effectById(e.id) : nullptr;
            if (!def) continue;
            float v[8] = {};
            for (int i = 0; i < 8 && i < def->params.size(); ++i) v[i] = float(i < e.params.size() ? e.params[i] : def->params[i].def);
            if (e.id == "blur") { t = blur(t, v[0] * 0.0010 * t->h); continue; }
            GLuint prog = effectProgram(*def);
            if (!prog) continue;
            Target s = target(t->w, t->h);
            use(prog);
            into(s);
            bind(0, t->tex);
            u1i("tex", 0);
            u2f("res", t->w, t->h);
            u1f("time", seconds);
            glUniform1fv(loc("p"), 8, v);
            quad();
            t = s;
        }
        return t;
    }

    void drawQuad(const Target& dst, GLuint tex, const Placement& pl, double opacity, const Clip* c, double dim = 1) {
        if (!use(program("draw", kQuadVs, kDrawFs))) return;
        into(dst, true);
        bind(0, tex);
        u1i("tex", 0);
        u2f("center", pl.center.x(), pl.center.y());
        u2f("halfSize", pl.size.width() / 2, pl.size.height() / 2);
        u2f("canvas", dst->w, dst->h);
        u1f("rot", pl.rot * M_PI / 180);
        u1f("opacity", opacity);
        u1f("dim", dim);
        u2f("flip", c && c->flipH ? 1 : 0, c && c->flipV ? 1 : 0);
        u2f("sizePx", std::max(1.0, pl.size.width()), std::max(1.0, pl.size.height()));
        u1i("maskType", c ? c->mask.type : 0);
        if (c && c->mask.type) {
            u4f("mask", c->mask.x, c->mask.y, c->mask.w, c->mask.h);
            u1f("feather", c->mask.feather);
            u1f("maskRot", c->mask.rot * M_PI / 180);
            u1i("maskInvert", c->mask.invert);
        }
        quad();
    }

    // Draws a clip, fully finished, over `dst`.
    void drawClip(const Project& p, const Clip& c, double local, const Target& dst, double opacityScale) {
        QSizeF canvas(dst->w, dst->h);
        QSizeF natural = naturalSize(p, c);
        AnimState an = animState(c, local, c.fromMedia() ? 0 : natural.height() / 1080.0 * c.scale.at(local));
        Placement pl = placeClip(c, local, canvas, natural);
        pl.center += QPointF(an.dx * canvas.width(), an.dy * canvas.height());
        pl.size *= an.scale;
        pl.rot += an.rot;
        double opacity = std::clamp(c.opacity.at(local) * an.opacity, 0.0, 1.0) * opacityScale;
        if (opacity <= 0 || pl.size.width() < 0.5 || pl.size.height() < 0.5) return;
        QSize want(int(std::ceil(std::min(pl.size.width(), 16384.0))), int(std::ceil(std::min(pl.size.height(), 16384.0))));
        Target raw = sourceStage(p, c, local, want, an, canvas.height(), c.scale.at(local));
        if (!raw) return;
        if (c.bgFill && c.fromMedia()) {
            if (c.bgFill == 1) {
                Target small = target(std::max(2, dst->w / 4), std::max(2, dst->h / 4));
                clear(small, 0, 0, 0, 0);
                Clip plain;
                plain.fit = 1;
                drawQuad(small, raw->tex, placeClip(plain, 0, QSizeF(small->w, small->h), natural), 1, nullptr);
                Target soft = blur(small, small->h * 0.09);
                drawQuad(dst, soft->tex, {{canvas.width() / 2, canvas.height() / 2}, canvas, 0}, opacity, nullptr, 0.72);
            } else {
                const QColor& k = c.bgColor;
                Target flat = target(2, 2, false);
                clear(flat, k.redF(), k.greenF(), k.blueF(), 1);
                drawQuad(dst, flat->tex, {{canvas.width() / 2, canvas.height() / 2}, canvas, 0}, opacity, nullptr);
            }
        }
        Target done = effectStage(c, adjustStage(c, raw), local / p.fps());
        drawQuad(dst, done->tex, pl, opacity, &c);
    }

    void composite(Target& canvas, const Target& layer, const QString& blend, double opacity) {
        int mode = 0;
        for (int i = 0; i < blendModes().size(); ++i)
            if (blendModes()[i].first == blend) mode = i;
        if (!use(program("blend", kFullVs, kBlendFs))) return;
        Target next = target(canvas->w, canvas->h);
        into(next);
        bind(0, canvas->tex);
        bind(1, layer->tex);
        u1i("dst", 0);
        u1i("src", 1);
        u1i("mode", mode);
        u1f("opacity", opacity);
        quad();
        canvas = next;
    }

    QImage render(const Project& p, qint64 frame, QSize out, const Options& opt) {
        if (!ctx || out.isEmpty()) return {};
        if (QOpenGLContext::currentContext() != ctx.get()) ctx->makeCurrent(surface.get());
        ++tick;
        Target canvas = target(out.width(), out.height());
        clear(canvas, 0, 0, 0, opt.transparent ? 0 : 1);
        for (const auto& t : p.tracks) {
            if (t.kind != TrackKind::Video || t.hidden) continue;
            const auto spans = edit::transitions(p, t);
            const edit::TransSpan* span = nullptr;
            for (const auto& s : spans)
                if (frame >= s.a && frame < s.b) { span = &s; break; }
            if (span) {
                const TransitionDef* def = transitionById(span->tr.id);
                GLuint prog = def ? transitionProgram(*def) : 0;
                if (prog) {
                    Target a = target(out.width(), out.height()), b = target(out.width(), out.height());
                    clear(a, 0, 0, 0, 0);
                    clear(b, 0, 0, 0, 0);
                    if (span->from) drawClip(p, *span->from, double(frame - span->from->start), a, 1);
                    if (span->to) drawClip(p, *span->to, double(frame - span->to->start), b, 1);
                    Target mixd = target(out.width(), out.height());
                    use(prog);
                    into(mixd);
                    bind(0, a->tex);
                    bind(1, b->tex);
                    u1i("ta", 0);
                    u1i("tb", 1);
                    u1f("t", (double(frame - span->a) + 0.5) / double(span->b - span->a));
                    u1f("asp", double(out.width()) / out.height());
                    quad();
                    composite(canvas, mixd, (span->to ? span->to : span->from)->blend, 1);
                    continue;
                }
            }
            for (const auto& c : t.clips) {
                if (frame < c.start || frame >= c.end()) continue;
                double local = double(frame - c.start);
                bool layered = c.blend != "normal" || (c.bgFill && c.opacity.at(local) < 1);
                if (!layered) { drawClip(p, c, local, canvas, 1); break; }
                Target layer = target(out.width(), out.height());
                clear(layer, 0, 0, 0, 0);
                double op = std::max(1e-4, c.opacity.at(local));
                drawClip(p, c, local, layer, 1 / op);
                composite(canvas, layer, c.blend, op);
                break;
            }
        }
        Target final8 = target(out.width(), out.height(), false);
        copy(canvas->tex, final8);
        QImage img(out, opt.transparent ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        glReadPixels(0, 0, out.width(), out.height(), GL_BGRA, GL_UNSIGNED_BYTE, img.bits());
        if (opt.prewarm) prewarm(p, frame);
        evict();
        return img;
    }
    void evict() {
        for (auto it = sources.begin(); it != sources.end();) {
            // Open files and decoders are heavy; let go of clips that haven't been on screen lately.
            bool idle = tick - it->second->used > (sources.size() > 6 ? 10u : 120u);
            if (idle && it->second->mx->try_lock()) {
                it->second->mx->unlock();
                dropSource(*it->second);
                it = sources.erase(it);
            } else ++it;
        }
        if (stills.size() > 60)
            for (auto it = stills.begin(); it != stills.end();) {
                if (tick - it->used > 30) { glDeleteTextures(1, &it->tex); it = stills.erase(it); }
                else ++it;
            }
    }
};

Compositor::Compositor() : d(std::make_unique<Impl>()) {}
Compositor::~Compositor() = default;

std::shared_ptr<QOffscreenSurface> Compositor::createSurface() {
    QSurfaceFormat f;
    f.setVersion(3, 3);
    f.setProfile(QSurfaceFormat::CoreProfile);
    f.setRenderableType(QSurfaceFormat::OpenGL);
    // Windows may back this with a hidden window, which must also be destroyed on the UI thread.
    auto* s = new QOffscreenSurface;
    s->setFormat(f);
    s->create();
    return std::shared_ptr<QOffscreenSurface>(s, [](QOffscreenSurface* x) {
        if (QCoreApplication::instance() && QThread::currentThread() != QCoreApplication::instance()->thread()) x->deleteLater();
        else delete x;
    });
}
bool Compositor::init(std::shared_ptr<QOffscreenSurface> s, QString* error) { return d->init(std::move(s), error); }
QImage Compositor::render(const Project& p, qint64 frame, QSize out, const Options& o) { return d->render(p, frame, out, o); }
void Compositor::addMemoryStill(const QString& key, const QImage& img) { d->memory.insert(key, img); }
QString Compositor::shaderErrors() const { return d->errors.join("\n"); }
void Compositor::compileAll() {
    d->ctx->makeCurrent(d->surface.get());
    for (const auto& e : effects())
        if (!e.glsl.isEmpty()) d->effectProgram(e);
    for (const auto& t : transitionDefs()) d->transitionProgram(t);
    d->program("source", kFullVs, kSourceFs);
    d->program("adjust", kFullVs, kAdjustFs);
    d->program("gauss", kFullVs, kBlurFs);
    d->program("copy", kFullVs, kCopyFs);
    d->program("draw", kQuadVs, kDrawFs);
    d->program("blend", kFullVs, kBlendFs);
}

}  // namespace rc
