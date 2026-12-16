#include <Geode/Geode.hpp>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <dlfcn.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <sys/prctl.h>
#include <time.h>
#include <atomic>
#include <cstring>
#include <string>
#include <algorithm>
using namespace geode::prelude;
namespace {
using GetDisplay=EGLDisplay(EGLAPIENTRY*)(EGLNativeDisplayType);
using Initialize=EGLBoolean(EGLAPIENTRY*)(EGLDisplay,EGLint*,EGLint*);
using CreateContext=EGLContext(EGLAPIENTRY*)(EGLDisplay,EGLConfig,EGLContext,const EGLint*);
using CreateWindow=EGLSurface(EGLAPIENTRY*)(EGLDisplay,EGLConfig,EGLNativeWindowType,const EGLint*);
using MakeCurrent=EGLBoolean(EGLAPIENTRY*)(EGLDisplay,EGLSurface,EGLSurface,EGLContext);
using Swap=EGLBoolean(EGLAPIENTRY*)(EGLDisplay,EGLSurface);
using DestroyContext=EGLBoolean(EGLAPIENTRY*)(EGLDisplay,EGLContext);
using Terminate=EGLBoolean(EGLAPIENTRY*)(EGLDisplay);
GetDisplay oGetDisplay{}; Initialize oInitialize{}; CreateContext oCreateContext{}; CreateWindow oCreateWindow{};
MakeCurrent oMakeCurrent{}; Swap oSwap{}; DestroyContext oDestroyContext{}; Terminate oTerminate{};
std::atomic<unsigned long long> nGetDisplay{0},nInitialize{0},nCreateContext{0},nCreateWindow{0},nMakeCurrent{0},nSwap{0},nDestroy{0},nTerminate{0};
std::atomic<long long> gameThreadTid{0};
std::atomic<EGLDisplay> gameDisplay{EGL_NO_DISPLAY};
std::atomic<EGLSurface> gameSurface{EGL_NO_SURFACE};
std::atomic<EGLContext> gameContext{EGL_NO_CONTEXT};
long long tid(){return (long long)syscall(SYS_gettid);}
std::string tname(){char n[64]{};return prctl(PR_GET_NAME,n,0,0,0)==0?n:"unknown";}
const char* owner(void*p,Dl_info&i){return p&&dladdr(p,&i)&&i.dli_fname?i.dli_fname:"unresolved";}
double nowSeconds(){timespec ts{};clock_gettime(CLOCK_MONOTONIC,&ts);return (double)ts.tv_sec+(double)ts.tv_nsec/1000000000.0;}
struct FrameStats { double previous=0.0,sum=0.0,min=1e9,max=0.0; unsigned count=0; } frameStats;
template<class F,class D> bool hook(const char*name,D detour,F&orig,tulip::hook::AbstractFunction sig,const char*lib){
 void*p=dlsym(RTLD_DEFAULT,name);Dl_info i{};const char*o=owner(p,i);
 if(!p||!strstr(o,lib)||strstr(o,"angle")){log::warn("GLES_DIAG_HOOK {} SKIP owner={}",name,o);return false;}
 tulip::hook::WrapperMetadata m{.m_convention=geode::hook::createConvention(tulip::hook::TulipConvention::Default),.m_abstract=sig};
 auto w=geode::hook::createWrapper(p,m);if(w.isErr()){log::error("GLES_DIAG_HOOK {} WRAPPER_FAIL {}",name,w.unwrapErr());return false;}
 orig=(F)w.unwrap();auto h=Mod::get()->hook(p,detour,std::string("Original GLES diagnostic ")+name,tulip::hook::TulipConvention::Default);
 if(h.isErr()){orig=nullptr;log::error("GLES_DIAG_HOOK {} INSTALL_FAIL {}",name,h.unwrapErr());return false;}
 log::info("GLES_DIAG_HOOK {} PASS owner={} passthrough=yes",name,o);return true;
}
EGLint cfg(EGLDisplay d,EGLConfig c,EGLint attr){EGLint v=-1;if(c)eglGetConfigAttrib(d,c,attr,&v);return v;}
void logConfig(EGLDisplay d,EGLConfig c){
 log::info("GLES_DIAG_EGL_CONFIG id={} buffer={} rgba={}/{}/{}/{} depth={} stencil={} samples={} sample_buffers={} surface_type=0x{:x} renderable=0x{:x} conformant=0x{:x} native_visual={}",
 cfg(d,c,EGL_CONFIG_ID),cfg(d,c,EGL_BUFFER_SIZE),cfg(d,c,EGL_RED_SIZE),cfg(d,c,EGL_GREEN_SIZE),cfg(d,c,EGL_BLUE_SIZE),cfg(d,c,EGL_ALPHA_SIZE),cfg(d,c,EGL_DEPTH_SIZE),cfg(d,c,EGL_STENCIL_SIZE),cfg(d,c,EGL_SAMPLES),cfg(d,c,EGL_SAMPLE_BUFFERS),cfg(d,c,EGL_SURFACE_TYPE),cfg(d,c,EGL_RENDERABLE_TYPE),cfg(d,c,EGL_CONFORMANT),cfg(d,c,EGL_NATIVE_VISUAL_ID));
}
void glInfo(const char*phase){
 if(eglGetCurrentContext()==EGL_NO_CONTEXT)return;
 auto s=[](GLenum e){auto p=glGetString(e);return p?(const char*)p:"unavailable";};
 GLint mt=0,units=0;glGetIntegerv(GL_MAX_TEXTURE_SIZE,&mt);glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS,&units);
 auto ext=s(GL_EXTENSIONS);
 log::info("GLES_DIAG_GL_INFO phase={} tid={} thread={} vendor={} renderer={} version={} glsl={} max_texture={} fragment_units={} extensions={}",phase,tid(),tname(),s(GL_VENDOR),s(GL_RENDERER),s(GL_VERSION),s(GL_SHADING_LANGUAGE_VERSION),mt,units,ext);
}
void glCaps(){
 if(eglGetCurrentContext()==EGL_NO_CONTEXT)return;
 GLint texture=0,cube=0,renderbuffer=0,attribs=0,vertexTex=0,fragmentTex=0,combined=0,vertexUniform=0,fragmentUniform=0,compressed=0,viewport[2]={0,0};
 glGetIntegerv(GL_MAX_TEXTURE_SIZE,&texture);
 glGetIntegerv(GL_MAX_CUBE_MAP_TEXTURE_SIZE,&cube);
 glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE,&renderbuffer);
 glGetIntegerv(GL_MAX_VERTEX_ATTRIBS,&attribs);
 glGetIntegerv(GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS,&vertexTex);
 glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS,&fragmentTex);
 glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS,&combined);
 glGetIntegerv(GL_MAX_VERTEX_UNIFORM_VECTORS,&vertexUniform);
 glGetIntegerv(GL_MAX_FRAGMENT_UNIFORM_VECTORS,&fragmentUniform);
 glGetIntegerv(GL_NUM_COMPRESSED_TEXTURE_FORMATS,&compressed);
 glGetIntegerv(GL_MAX_VIEWPORT_DIMS,viewport);
 const char* e=(const char*)glGetString(GL_EXTENSIONS);if(!e)e="";
 auto has=[&](const char*n){return strstr(e,n)!=nullptr;};
 GLint formats[256]={};GLint queried=std::min(compressed,256);
 if(queried>0)glGetIntegerv(GL_COMPRESSED_TEXTURE_FORMATS,formats);
 int etc2Formats=0;
 for(GLint i=0;i<queried;++i)if(formats[i]>=0x9270&&formats[i]<=0x9279)++etc2Formats;
 log::info("GLES_DIAG_CAPS max_texture={} max_cube={} max_renderbuffer={} max_viewport={}x{} vertex_attribs={} vertex_tex_units={} fragment_tex_units={} combined_tex_units={} vertex_uniform_vec4={} fragment_uniform_vec4={} compressed_formats={} compressed_formats_queried={}",
 texture,cube,renderbuffer,viewport[0],viewport[1],attribs,vertexTex,fragmentTex,combined,vertexUniform,fragmentUniform,compressed,queried);
 log::info("GLES_DIAG_EXT_SUPPORT astc_ldr={} etc2_core_format_count={}/10 etc2_core_complete={} s3tc={} qcom_tiled_rendering={} qcom_framebuffer_fetch={} ext_memory_object={} ext_buffer_storage={} egl_image={} native_fence={} timer_query={}",
 has("GL_KHR_texture_compression_astc_ldr"),etc2Formats,compressed>=10&&etc2Formats==10,has("GL_EXT_texture_compression_s3tc"),has("GL_QCOM_tiled_rendering"),has("GL_QCOM_shader_framebuffer_fetch"),has("GL_EXT_memory_object"),has("GL_EXT_buffer_storage"),has("GL_OES_EGL_image"),has("GL_ANDROID_native_fence_sync"),has("GL_EXT_disjoint_timer_query"));
}
void frameSample(unsigned long long swap){
 double t=nowSeconds();
 if(frameStats.previous>0.0){double dt=t-frameStats.previous;if(dt>=0.0&&dt<10.0){frameStats.sum+=dt;frameStats.min=std::min(frameStats.min,dt);frameStats.max=std::max(frameStats.max,dt);++frameStats.count;}}
 frameStats.previous=t;
 if(frameStats.count>=120){double avg=frameStats.sum/frameStats.count;double fps=avg>0.0?1.0/avg:0.0;
 log::info("GLES_DIAG_FRAME_STATS swap={} samples={} fps_avg={:.2f} frametime_avg_ms={:.3f} frametime_min_ms={:.3f} frametime_max_ms={:.3f} gpu_time=UNAVAILABLE cpu_frame_time=UNAVAILABLE",
 swap,frameStats.count,fps,avg*1000.0,frameStats.min*1000.0,frameStats.max*1000.0);
 frameStats.sum=0.0;frameStats.min=1e9;frameStats.max=0.0;frameStats.count=0;
 }
}
EGLDisplay EGLAPIENTRY hGetDisplay(EGLNativeDisplayType n){auto r=oGetDisplay(n);auto k=++nGetDisplay;log::info("GLES_DIAG_EGL_GET_DISPLAY #{} ok={} tid={} thread={} display={}",k,r!=EGL_NO_DISPLAY,tid(),tname(),(void*)r);return r;}
EGLBoolean EGLAPIENTRY hInitialize(EGLDisplay d,EGLint*a,EGLint*b){auto r=oInitialize(d,a,b);auto k=++nInitialize;const char*v=r?eglQueryString(d,EGL_VENDOR):nullptr;const char*ver=r?eglQueryString(d,EGL_VERSION):nullptr;const char*ex=r?eglQueryString(d,EGL_EXTENSIONS):nullptr;log::info("GLES_DIAG_EGL_INITIALIZE #{} ok={} initialize_major_out={} initialize_minor_out={} egl_query_version={} vendor={} extensions={}",k,r==EGL_TRUE,a?*a:-1,b?*b:-1,ver?ver:"?",v?v:"?",ex?ex:"?");return r;}
EGLContext EGLAPIENTRY hCreateContext(EGLDisplay d,EGLConfig c,EGLContext s,const EGLint*a){auto r=oCreateContext(d,c,s,a);auto k=++nCreateContext;int ver=0,flags=0,profile=0;if(a)for(int i=0;i<64&&a[i]!=EGL_NONE;i+=2){if(a[i]==EGL_CONTEXT_CLIENT_VERSION)ver=a[i+1];}if(r!=EGL_NO_CONTEXT){long long expected=0;gameThreadTid.compare_exchange_strong(expected,tid());if(gameThreadTid.load()==tid()){gameDisplay.store(d);gameContext.store(r);}}log::info("GLES_DIAG_EGL_CREATE_CONTEXT #{} ok={} requested_es={} tid={} thread={} context={} game_thread={}",k,r!=EGL_NO_CONTEXT,ver,tid(),tname(),(void*)r,gameThreadTid.load()==tid());return r;}
EGLSurface EGLAPIENTRY hCreateWindow(EGLDisplay d,EGLConfig c,EGLNativeWindowType w,const EGLint*a){auto r=oCreateWindow(d,c,w,a);auto k=++nCreateWindow;EGLint x=0,y=0;if(r!=EGL_NO_SURFACE){eglQuerySurface(d,r,EGL_WIDTH,&x);eglQuerySurface(d,r,EGL_HEIGHT,&y);if(gameThreadTid.load()==tid()){gameDisplay.store(d);gameSurface.store(r);logConfig(d,c);}}log::info("GLES_DIAG_EGL_WINDOW #{} ok={} size={}x{} surface={} game_candidate={}",k,r!=EGL_NO_SURFACE,x,y,(void*)r,gameThreadTid.load()==tid());return r;}
EGLBoolean EGLAPIENTRY hMakeCurrent(EGLDisplay d,EGLSurface draw,EGLSurface read,EGLContext c){auto r=oMakeCurrent(d,draw,read,c);auto k=++nMakeCurrent;bool gameThread=gameThreadTid.load()==tid();bool gameContextMatch=c!=EGL_NO_CONTEXT&&c==gameContext.load();if(r&&gameThread&&gameContextMatch)glInfo("GAME_MAKE_CURRENT");bool gameDrawMatch=draw!=EGL_NO_SURFACE&&d==gameDisplay.load()&&draw==gameSurface.load();log::info("GLES_DIAG_EGL_MAKE_CURRENT #{} ok={} tid={} thread={} context={} draw={} game_thread={} game_context={} game_draw={}",k,r==EGL_TRUE,tid(),tname(),(void*)c,(void*)draw,gameThread,gameContextMatch,gameDrawMatch);return r;}
EGLBoolean EGLAPIENTRY hSwap(EGLDisplay d,EGLSurface s){auto current=eglGetCurrentContext();auto k=nSwap.load()+1;bool gameThread=gameThreadTid.load()==tid();bool gameContextMatch=current!=EGL_NO_CONTEXT&&current==gameContext.load();bool gameSurfaceMatch=gameThread&&gameContextMatch&&d==gameDisplay.load()&&s==gameSurface.load();if(gameSurfaceMatch){frameSample(k);if(k<=12||k%120==0){GLint fb=0,depthBits=0,stencilBits=0;EGLint width=0,height=0,renderBuffer=0,swapBehavior=0;glGetIntegerv((GLenum)0x8CA6,&fb);glGetIntegerv(GL_DEPTH_BITS,&depthBits);glGetIntegerv(GL_STENCIL_BITS,&stencilBits);eglQuerySurface(d,s,EGL_WIDTH,&width);eglQuerySurface(d,s,EGL_HEIGHT,&height);eglQuerySurface(d,s,EGL_RENDER_BUFFER,&renderBuffer);eglQuerySurface(d,s,EGL_SWAP_BEHAVIOR,&swapBehavior);log::info("GLES_DIAG_FRAMEBUFFER phase=PRE_SWAP swap={} tid={} context={} surface={} binding={} type={} size={}x{} depth_bits={} stencil_bits={} render_buffer={} swap_behavior={}",k,tid(),(void*)current,(void*)s,fb,fb==0?"DEFAULT":"NON_DEFAULT",width,height,depthBits,stencilBits,renderBuffer,swapBehavior);}if(k==1||k%600==0)glCaps();}
auto r=oSwap(d,s);k=++nSwap;if(k<=12||k%120==0||gameSurfaceMatch)log::info("GLES_DIAG_PRESENT swap={} ok={} game_surface={} game_thread={} game_context={} tid={} thread={} current_context={} surface={}",k,r==EGL_TRUE,gameSurfaceMatch,gameThread,gameContextMatch,tid(),tname(),current!=EGL_NO_CONTEXT,(void*)s);return r;}
EGLBoolean EGLAPIENTRY hDestroy(EGLDisplay d,EGLContext c){auto r=oDestroyContext(d,c);if(r&&c==gameContext.load()){gameContext.store(EGL_NO_CONTEXT);frameStats=FrameStats{};}log::info("GLES_DIAG_EGL_DESTROY_CONTEXT #{} ok={} context={}",++nDestroy,r==EGL_TRUE,(void*)c);return r;}
EGLBoolean EGLAPIENTRY hTerminate(EGLDisplay d){auto r=oTerminate(d);if(r&&d==gameDisplay.load()){gameDisplay.store(EGL_NO_DISPLAY);gameSurface.store(EGL_NO_SURFACE);gameContext.store(EGL_NO_CONTEXT);gameThreadTid.store(0);frameStats=FrameStats{};}log::info("GLES_DIAG_EGL_TERMINATE #{} ok={}",++nTerminate,r==EGL_TRUE);return r;}
void installAll(){
 hook("eglGetDisplay",&hGetDisplay,oGetDisplay,tulip::hook::AbstractFunction::from<EGLDisplay(EGLNativeDisplayType)>(),"libEGL.so");
 hook("eglInitialize",&hInitialize,oInitialize,tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay,EGLint*,EGLint*)>(),"libEGL.so");
 hook("eglCreateContext",&hCreateContext,oCreateContext,tulip::hook::AbstractFunction::from<EGLContext(EGLDisplay,EGLConfig,EGLContext,const EGLint*)>(),"libEGL.so");
 hook("eglCreateWindowSurface",&hCreateWindow,oCreateWindow,tulip::hook::AbstractFunction::from<EGLSurface(EGLDisplay,EGLConfig,EGLNativeWindowType,const EGLint*)>(),"libEGL.so");
 hook("eglMakeCurrent",&hMakeCurrent,oMakeCurrent,tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay,EGLSurface,EGLSurface,EGLContext)>(),"libEGL.so");
 hook("eglSwapBuffers",&hSwap,oSwap,tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay,EGLSurface)>(),"libEGL.so");
 hook("eglDestroyContext",&hDestroy,oDestroyContext,tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay,EGLContext)>(),"libEGL.so");
 hook("eglTerminate",&hTerminate,oTerminate,tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay)>(),"libEGL.so");
 log::info("GLES_DIAG_STARTUP early_load=yes route=SYSTEM_EGL_ONLY angle=NEVER_LOADED vulkan=NO_GLES_HOOKS=YES readback=NO");
 log::info("GLES_DIAG_INITIAL_SNAPSHOT tid={} thread={} existing_context={} existing_display={} swaps_seen={}",tid(),tname(),eglGetCurrentContext()!=EGL_NO_CONTEXT,(void*)eglGetCurrentDisplay(),nSwap.load());
}
}
$on_mod(Loaded){installAll();log::info("GLES_DIAG_READY scope=process_start_to_exit passive=true suite=EGL_CONFIG_GL_CAPS_FRAME_TIMING");}
