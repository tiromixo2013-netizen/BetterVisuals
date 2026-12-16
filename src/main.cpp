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
GetDisplay oGetDisplay{}; Initialize oInitialize{}; CreateContext oCreateContext{}; CreateWindow oCreateWindow{};
MakeCurrent oMakeCurrent{}; Swap oSwap{}; DestroyContext oDestroyContext{}; Terminate oTerminate{};
std::atomic<unsigned long long> nGetDisplay{0},nInitialize{0},nCreateContext{0},nCreateWindow{0},nMakeCurrent{0},nSwap{0},nDestroy{0},nTerminate{0};
EGLDisplay gameDisplay=EGL_NO_DISPLAY; EGLSurface gameSurface=EGL_NO_SURFACE; EGLContext gameContext=EGL_NO_CONTEXT;
using DrawElements=void(GL_APIENTRY*)(GLenum,GLsizei,GLenum,const void*);
using DrawArrays=void(GL_APIENTRY*)(GLenum,GLint,GLsizei);
using Clear=void(GL_APIENTRY*)(GLbitfield);
using BindTexture=void(GL_APIENTRY*)(GLenum,GLuint);
using TexImage2D=void(GL_APIENTRY*)(GLenum,GLint,GLint,GLsizei,GLsizei,GLint,GLenum,GLenum,const void*);
using CompressedTexImage2D=void(GL_APIENTRY*)(GLenum,GLint,GLenum,GLsizei,GLsizei,GLint,GLsizei,const void*);
using BufferData=void(GL_APIENTRY*)(GLenum,GLsizeiptr,const void*,GLenum);
using CreateShader=GLuint(GL_APIENTRY*)(GLenum);
using UseProgram=void(GL_APIENTRY*)(GLuint);
DrawElements oDrawElements{}; DrawArrays oDrawArrays{}; Clear oClear{}; BindTexture oBindTexture{};
TexImage2D oTexImage2D{}; CompressedTexImage2D oCompressedTexImage2D{}; BufferData oBufferData{};
CreateShader oCreateShader{}; UseProgram oUseProgram{};
std::atomic<unsigned long long> nDrawElements{0},nDrawArrays{0},nClear{0},nBindTexture{0},
 nTexImage2D{0},nCompressedTexImage2D{0},nBufferData{0},nCreateShader{0},nUseProgram{0};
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
EGLContext EGLAPIENTRY hCreateContext(EGLDisplay d,EGLConfig c,EGLContext s,const EGLint*a){auto r=oCreateContext(d,c,s,a);auto k=++nCreateContext;int ver=0;if(a)for(int i=0;i<64&&a[i]!=EGL_NONE;i+=2)if(a[i]==EGL_CONTEXT_CLIENT_VERSION)ver=a[i+1];log::info("GLES_DIAG_EGL_CREATE_CONTEXT #{} ok={} requested_es={} tid={} thread={} context={}",k,r!=EGL_NO_CONTEXT,ver,tid(),tname(),(void*)r);return r;}
EGLSurface EGLAPIENTRY hCreateWindow(EGLDisplay d,EGLConfig c,EGLNativeWindowType w,const EGLint*a){auto r=oCreateWindow(d,c,w,a);auto k=++nCreateWindow;EGLint x=0,y=0;if(r!=EGL_NO_SURFACE){eglQuerySurface(d,r,EGL_WIDTH,&x);eglQuerySurface(d,r,EGL_HEIGHT,&y);}log::info("GLES_DIAG_EGL_WINDOW #{} ok={} size={}x{} surface={}",k,r!=EGL_NO_SURFACE,x,y,(void*)r);return r;}
EGLBoolean EGLAPIENTRY hMakeCurrent(EGLDisplay d,EGLSurface draw,EGLSurface read,EGLContext c){auto r=oMakeCurrent(d,draw,read,c);auto k=++nMakeCurrent;if(r){gameDisplay=d;gameSurface=draw;gameContext=c;glInfo("MAKE_CURRENT");}log::info("GLES_DIAG_EGL_MAKE_CURRENT #{} ok={} tid={} thread={} context={} draw={}",k,r==EGL_TRUE,tid(),tname(),(void*)c,(void*)draw);return r;}
void logGlesCounters(unsigned long long frame);
EGLBoolean EGLAPIENTRY hSwap(EGLDisplay d,EGLSurface s){auto r=oSwap(d,s);auto k=++nSwap;if(k<=12||k%120==0)log::info("GLES_DIAG_PRESENT swap={} ok={} game_surface={} tid={} thread={} current_context={}",k,r==EGL_TRUE,d==gameDisplay&&s==gameSurface,tid(),tname(),eglGetCurrentContext()!=EGL_NO_CONTEXT);if(k%300==0)logGlesCounters(k);return r;}
EGLBoolean EGLAPIENTRY hDestroy(EGLDisplay d,EGLContext c){auto r=oDestroyContext(d,c);log::info("GLES_DIAG_EGL_DESTROY_CONTEXT #{} ok={} context={}",++nDestroy,r==EGL_TRUE,(void*)c);return r;}
EGLBoolean EGLAPIENTRY hTerminate(EGLDisplay d){auto r=oTerminate(d);log::info("GLES_DIAG_EGL_TERMINATE #{} ok={}",++nTerminate,r==EGL_TRUE);return r;}
void GL_APIENTRY hDrawElements(GLenum m,GLsizei n,GLenum t,const void*p){oDrawElements(m,n,t,p);++nDrawElements;}
void GL_APIENTRY hDrawArrays(GLenum m,GLint f,GLsizei n){oDrawArrays(m,f,n);++nDrawArrays;}
void GL_APIENTRY hClear(GLbitfield m){oClear(m);++nClear;}
void GL_APIENTRY hBindTexture(GLenum t,GLuint n){oBindTexture(t,n);++nBindTexture;}
void GL_APIENTRY hTexImage2D(GLenum a,GLint b,GLint c,GLsizei d,GLsizei e,GLint f,GLenum g,GLenum h,const void*i){oTexImage2D(a,b,c,d,e,f,g,h,i);++nTexImage2D;}
void GL_APIENTRY hCompressedTexImage2D(GLenum a,GLint b,GLenum c,GLsizei d,GLsizei e,GLint f,GLsizei g,const void*h){oCompressedTexImage2D(a,b,c,d,e,f,g,h);++nCompressedTexImage2D;}
void GL_APIENTRY hBufferData(GLenum t,GLsizeiptr s,const void*d,GLenum u){oBufferData(t,s,d,u);++nBufferData;}
GLuint GL_APIENTRY hCreateShader(GLenum t){++nCreateShader;return oCreateShader(t);}
void GL_APIENTRY hUseProgram(GLuint p){oUseProgram(p);++nUseProgram;}
void logGlesCounters(unsigned long long frame){
 log::info("GLES_DIAG_GLES_COUNTERS swaps={} draw_elements={} draw_arrays={} clear={} bind_texture={} tex_image_2d={} compressed_tex_image_2d={} buffer_data={} create_shader={} use_program={}",
 frame,nDrawElements.load(),nDrawArrays.load(),nClear.load(),nBindTexture.load(),nTexImage2D.load(),nCompressedTexImage2D.load(),nBufferData.load(),nCreateShader.load(),nUseProgram.load());
}
void installAll(){
 hook("eglGetDisplay",&hGetDisplay,oGetDisplay,tulip::hook::AbstractFunction::from<EGLDisplay(EGLNativeDisplayType)>(),"libEGL.so");
 hook("eglInitialize",&hInitialize,oInitialize,tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay,EGLint*,EGLint*)>(),"libEGL.so");
 hook("eglCreateContext",&hCreateContext,oCreateContext,tulip::hook::AbstractFunction::from<EGLContext(EGLDisplay,EGLConfig,EGLContext,const EGLint*)>(),"libEGL.so");
 hook("eglCreateWindowSurface",&hCreateWindow,oCreateWindow,tulip::hook::AbstractFunction::from<EGLSurface(EGLDisplay,EGLConfig,EGLNativeWindowType,const EGLint*)>(),"libEGL.so");
 hook("eglMakeCurrent",&hMakeCurrent,oMakeCurrent,tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay,EGLSurface,EGLSurface,EGLContext)>(),"libEGL.so");
 hook("eglSwapBuffers",&hSwap,oSwap,tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay,EGLSurface)>(),"libEGL.so");
 hook("eglDestroyContext",&hDestroy,oDestroyContext,tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay,EGLContext)>(),"libEGL.so");
 hook("eglTerminate",&hTerminate,oTerminate,tulip::hook::AbstractFunction::from<EGLBoolean(EGLDisplay)>(),"libEGL.so");
 hook("glDrawElements",&hDrawElements,oDrawElements,tulip::hook::AbstractFunction::from<void(GLenum,GLsizei,GLenum,const void*)>(),"libGLESv2");
 hook("glDrawArrays",&hDrawArrays,oDrawArrays,tulip::hook::AbstractFunction::from<void(GLenum,GLint,GLsizei)>(),"libGLESv2");
 hook("glClear",&hClear,oClear,tulip::hook::AbstractFunction::from<void(GLbitfield)>(),"libGLESv2");
 hook("glBindTexture",&hBindTexture,oBindTexture,tulip::hook::AbstractFunction::from<void(GLenum,GLuint)>(),"libGLESv2");
 hook("glTexImage2D",&hTexImage2D,oTexImage2D,tulip::hook::AbstractFunction::from<void(GLenum,GLint,GLint,GLsizei,GLsizei,GLint,GLenum,GLenum,const void*)>(),"libGLESv2");
 hook("glCompressedTexImage2D",&hCompressedTexImage2D,oCompressedTexImage2D,tulip::hook::AbstractFunction::from<void(GLenum,GLint,GLenum,GLsizei,GLsizei,GLint,GLsizei,const void*)>(),"libGLESv2");
 hook("glBufferData",&hBufferData,oBufferData,tulip::hook::AbstractFunction::from<void(GLenum,GLsizeiptr,const void*,GLenum)>(),"libGLESv2");
 hook("glCreateShader",&hCreateShader,oCreateShader,tulip::hook::AbstractFunction::from<GLuint(GLenum)>(),"libGLESv2");
 hook("glUseProgram",&hUseProgram,oUseProgram,tulip::hook::AbstractFunction::from<void(GLuint)>(),"libGLESv2");
 log::info("GLES_DIAG_STARTUP early_load=yes route=SYSTEM_EGL_ONLY angle=NEVER_LOADED vulkan=NO_GL_MUTATION=YES");
 log::info("GLES_DIAG_INITIAL_SNAPSHOT tid={} thread={} existing_context={} existing_display={} swaps_seen={}",tid(),tname(),eglGetCurrentContext()!=EGL_NO_CONTEXT,(void*)eglGetCurrentDisplay(),nSwap.load());
}
}
$on_mod(Loaded){installAll();log::info("GLES_DIAG_READY scope=process_start_to_exit passive=true");}
