#include <Geode/Geode.hpp>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <dlfcn.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <sys/prctl.h>
#include <atomic>
#include <cstring>
#include <string>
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
using BindFramebuffer=void(GL_APIENTRY*)(GLenum,GLuint);
using CheckFramebufferStatus=GLenum(GL_APIENTRY*)(GLenum);
GetDisplay oGetDisplay{}; Initialize oInitialize{}; CreateContext oCreateContext{}; CreateWindow oCreateWindow{};
BindFramebuffer oBindFramebuffer{}; CheckFramebufferStatus oCheckFramebufferStatus{};
MakeCurrent oMakeCurrent{}; Swap oSwap{}; DestroyContext oDestroyContext{}; Terminate oTerminate{};
std::atomic<unsigned long long> nGetDisplay{0},nInitialize{0},nCreateContext{0},nCreateWindow{0},nMakeCurrent{0},nSwap{0},nDestroy{0},nTerminate{0};
std::atomic<unsigned long long> nFboBind{0},nFboStatus{0};
thread_local GLuint currentFbo=0;
std::atomic<long long> gameThreadTid{0};
std::atomic<EGLDisplay> gameDisplay{EGL_NO_DISPLAY};
std::atomic<EGLSurface> gameSurface{EGL_NO_SURFACE};
std::atomic<EGLContext> gameContext{EGL_NO_CONTEXT};
long long tid(){return (long long)syscall(SYS_gettid);}
std::string tname(){char n[64]{};return prctl(PR_GET_NAME,n,0,0,0)==0?n:"unknown";}
const char* owner(void*p,Dl_info&i){return p&&dladdr(p,&i)&&i.dli_fname?i.dli_fname:"unresolved";}
template<class F,class D> bool hook(const char*name,D detour,F&orig,tulip::hook::AbstractFunction sig,const char*lib){
 void*p=dlsym(RTLD_DEFAULT,name);Dl_info i{};const char*o=owner(p,i);
 if(!p||!strstr(o,lib)||strstr(o,"angle")){log::warn("GLES_DIAG_HOOK {} SKIP owner={}",name,o);return false;}
 tulip::hook::WrapperMetadata m{.m_convention=geode::hook::createConvention(tulip::hook::TulipConvention::Default),.m_abstract=sig};
 auto w=geode::hook::createWrapper(p,m);if(w.isErr()){log::error("GLES_DIAG_HOOK {} WRAPPER_FAIL {}",name,w.unwrapErr());return false;}
 orig=(F)w.unwrap();auto h=Mod::get()->hook(p,detour,std::string("Original GLES diagnostic ")+name,tulip::hook::TulipConvention::Default);
 if(h.isErr()){orig=nullptr;log::error("GLES_DIAG_HOOK {} INSTALL_FAIL {}",name,h.unwrapErr());return false;}
 log::info("GLES_DIAG_HOOK {} PASS owner={} passthrough=yes",name,o);return true;
}
void glInfo(const char*phase){
 if(eglGetCurrentContext()==EGL_NO_CONTEXT)return;
 auto s=[](GLenum e){auto p=glGetString(e);return p?(const char*)p:"unavailable";};
 GLint mt=0,units=0;glGetIntegerv(GL_MAX_TEXTURE_SIZE,&mt);glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS,&units);
 auto ext=s(GL_EXTENSIONS);
 log::info("GLES_DIAG_GL_INFO phase={} tid={} thread={} vendor={} renderer={} version={} glsl={} max_texture={} fragment_units={} extensions={}",phase,tid(),tname(),s(GL_VENDOR),s(GL_RENDERER),s(GL_VERSION),s(GL_SHADING_LANGUAGE_VERSION),mt,units,ext);
}
EGLDisplay EGLAPIENTRY hGetDisplay(EGLNativeDisplayType n){auto r=oGetDisplay(n);auto k=++nGetDisplay;log::info("GLES_DIAG_EGL_GET_DISPLAY #{} ok={} tid={} thread={} display={}",k,r!=EGL_NO_DISPLAY,tid(),tname(),(void*)r);return r;}
EGLBoolean EGLAPIENTRY hInitialize(EGLDisplay d,EGLint*a,EGLint*b){auto r=oInitialize(d,a,b);auto k=++nInitialize;auto v=eglQueryString(d,EGL_VENDOR);auto ver=eglQueryString(d,EGL_VERSION);auto ex=eglQueryString(d,EGL_EXTENSIONS);log::info("GLES_DIAG_EGL_INITIALIZE #{} ok={} version={}.{} vendor={} egl={} extensions={}",k,r==EGL_TRUE,a?*a:0,b?*b:0,v?v:"?",ver?ver:"?",ex?ex:"?");return r;}
EGLContext EGLAPIENTRY hCreateContext(EGLDisplay d,EGLConfig c,EGLContext s,const EGLint*a){auto r=oCreateContext(d,c,s,a);auto k=++nCreateContext;int ver=0;if(a)for(int i=0;i<64&&a[i]!=EGL_NONE;i+=2)if(a[i]==EGL_CONTEXT_CLIENT_VERSION)ver=a[i+1];if(r!=EGL_NO_CONTEXT){long long expected=0;gameThreadTid.compare_exchange_strong(expected,tid());if(gameThreadTid.load()==tid()){gameDisplay.store(d);gameContext.store(r);}}log::info("GLES_DIAG_EGL_CREATE_CONTEXT #{} ok={} requested_es={} tid={} thread={} context={} game_thread={}",k,r!=EGL_NO_CONTEXT,ver,tid(),tname(),(void*)r,gameThreadTid.load()==tid());return r;}
EGLSurface EGLAPIENTRY hCreateWindow(EGLDisplay d,EGLConfig c,EGLNativeWindowType w,const EGLint*a){auto r=oCreateWindow(d,c,w,a);auto k=++nCreateWindow;EGLint x=0,y=0;if(r!=EGL_NO_SURFACE){eglQuerySurface(d,r,EGL_WIDTH,&x);eglQuerySurface(d,r,EGL_HEIGHT,&y);if(gameThreadTid.load()==tid()){gameDisplay.store(d);gameSurface.store(r);}}log::info("GLES_DIAG_EGL_WINDOW #{} ok={} size={}x{} surface={} game_candidate={}",k,r!=EGL_NO_SURFACE,x,y,(void*)r,gameThreadTid.load()==tid());return r;}
EGLBoolean EGLAPIENTRY hMakeCurrent(EGLDisplay d,EGLSurface draw,EGLSurface read,EGLContext c){auto r=oMakeCurrent(d,draw,read,c);auto k=++nMakeCurrent;if(r&&c!=EGL_NO_CONTEXT)glInfo("MAKE_CURRENT");bool gameThread=gameThreadTid.load()==tid();bool gameContextMatch=c!=EGL_NO_CONTEXT&&c==gameContext.load();bool gameDrawMatch=draw!=EGL_NO_SURFACE&&d==gameDisplay.load()&&draw==gameSurface.load();log::info("GLES_DIAG_EGL_MAKE_CURRENT #{} ok={} tid={} thread={} context={} draw={} game_thread={} game_context={} game_draw={}",k,r==EGL_TRUE,tid(),tname(),(void*)c,(void*)draw,gameThread,gameContextMatch,gameDrawMatch);return r;}
EGLBoolean EGLAPIENTRY hSwap(EGLDisplay d,EGLSurface s){auto current=eglGetCurrentContext();auto k=nSwap.load()+1;bool gameThread=gameThreadTid.load()==tid();bool gameContextMatch=current!=EGL_NO_CONTEXT&&current==gameContext.load();bool gameSurfaceMatch=gameThread&&gameContextMatch&&d==gameDisplay.load()&&s==gameSurface.load();if(gameSurfaceMatch&&(k<=12||k%120==0)){GLint fb=0,depthBits=0,stencilBits=0;EGLint width=0,height=0;glGetIntegerv((GLenum)0x8CA6,&fb);glGetIntegerv(GL_DEPTH_BITS,&depthBits);glGetIntegerv(GL_STENCIL_BITS,&stencilBits);eglQuerySurface(d,s,EGL_WIDTH,&width);eglQuerySurface(d,s,EGL_HEIGHT,&height);log::info("GLES_DIAG_FRAMEBUFFER phase=PRE_SWAP swap={} tid={} context={} surface={} binding={} type={} size={}x{} depth_bits={} stencil_bits={}",k,tid(),(void*)current,(void*)s,fb,fb==0?"DEFAULT":"FBO",width,height,depthBits,stencilBits);}auto r=oSwap(d,s);k=++nSwap;if(k<=12||k%120==0||gameSurfaceMatch)log::info("GLES_DIAG_PRESENT swap={} ok={} game_surface={} game_thread={} game_context={} tid={} thread={} current_context={} surface={}",k,r==EGL_TRUE,gameSurfaceMatch,gameThread,gameContextMatch,tid(),tname(),current!=EGL_NO_CONTEXT,(void*)s);return r;}
void GL_APIENTRY hBindFramebuffer(GLenum target,GLuint framebuffer){
 oBindFramebuffer(target,framebuffer);
 if(target==GL_FRAMEBUFFER)currentFbo=framebuffer;
 if(eglGetCurrentContext()==gameContext.load()&&framebuffer!=0){
  auto k=++nFboBind;
  if(k<=80||k%240==0)log::info("GLES_DIAG_FBO_BIND #{} target=0x{:X} id={} tid={} thread={}",k,target,framebuffer,tid(),tname());
 }
}
GLenum GL_APIENTRY hCheckFramebufferStatus(GLenum target){
 auto r=oCheckFramebufferStatus(target);
 if(eglGetCurrentContext()==gameContext.load()&&currentFbo!=0){
  auto k=++nFboStatus;
  if(k<=80||k%240==0)log::info("GLES_DIAG_FBO_STATUS #{} target=0x{:X} id={} status=0x{:X} complete={}",k,target,currentFbo,r,r==GL_FRAMEBUFFER_COMPLETE);
 }
 return r;
}
EGLBoolean EGLAPIENTRY hDestroy(EGLDisplay d,EGLContext c){auto r=oDestroyContext(d,c);if(r&&c==gameContext.load())gameContext.store(EGL_NO_CONTEXT);log::info("GLES_DIAG_EGL_DESTROY_CONTEXT #{} ok={} context={}",++nDestroy,r==EGL_TRUE,(void*)c);return r;}
EGLBoolean EGLAPIENTRY hTerminate(EGLDisplay d){auto r=oTerminate(d);if(r&&d==gameDisplay.load()){gameDisplay.store(EGL_NO_DISPLAY);gameSurface.store(EGL_NO_SURFACE);gameContext.store(EGL_NO_CONTEXT);gameThreadTid.store(0);}log::info("GLES_DIAG_EGL_TERMINATE #{} ok={}",++nTerminate,r==EGL_TRUE);return r;}
void installAll(){
 hook("eglGetDisplay",&hGetDisplay,oGetDisplay,tulip::hook::AbstractFunction::from<EGLDisplay(EGLNativeDisplayType)>(),"libEGL.so");
 hook("eglInitialize",&hInitialize,oInitialize,tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay,EGLint*,EGLint*)>(),"libEGL.so");
 hook("eglCreateContext",&hCreateContext,oCreateContext,tulip::hook::AbstractFunction::from<EGLContext(EGLDisplay,EGLConfig,EGLContext,const EGLint*)>(),"libEGL.so");
 hook("eglCreateWindowSurface",&hCreateWindow,oCreateWindow,tulip::hook::AbstractFunction::from<EGLSurface(EGLDisplay,EGLConfig,EGLNativeWindowType,const EGLint*)>(),"libEGL.so");
 hook("eglMakeCurrent",&hMakeCurrent,oMakeCurrent,tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay,EGLSurface,EGLSurface,EGLContext)>(),"libEGL.so");
 hook("eglSwapBuffers",&hSwap,oSwap,tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay,EGLSurface)>(),"libEGL.so");
 hook("eglDestroyContext",&hDestroy,oDestroyContext,tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay,EGLContext)>(),"libEGL.so");
 hook("eglTerminate",&hTerminate,oTerminate,tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay)>(),"libEGL.so");
 hook("glBindFramebuffer",&hBindFramebuffer,oBindFramebuffer,tulip::hook::AbstractFunction::from<void(GLenum,GLuint)>(),"libGLESv2.so");
 hook("glCheckFramebufferStatus",&hCheckFramebufferStatus,oCheckFramebufferStatus,tulip::hook::AbstractFunction::from<GLenum(GLenum)>(),"libGLESv2.so");
 log::info("GLES_DIAG_STARTUP early_load=yes route=SYSTEM_EGL_ONLY angle=NEVER_LOADED vulkan=NO_GL_MUTATION=YES");
 log::info("GLES_DIAG_INITIAL_SNAPSHOT tid={} thread={} existing_context={} existing_display={} swaps_seen={}",tid(),tname(),eglGetCurrentContext()!=EGL_NO_CONTEXT,(void*)eglGetCurrentDisplay(),nSwap.load());
}
}
$on_mod(Loaded){installAll();log::info("GLES_DIAG_READY scope=process_start_to_exit passive=true");}
