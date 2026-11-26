#include <glad/glad.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

PFNGLACTIVETEXTUREPROC glad_glActiveTexture = NULL;
PFNGLATTACHSHADERPROC glad_glAttachShader = NULL;
PFNGLBINDBUFFERPROC glad_glBindBuffer = NULL;
PFNGLBINDFRAMEBUFFERPROC glad_glBindFramebuffer = NULL;
PFNGLBINDRENDERBUFFERPROC glad_glBindRenderbuffer = NULL;
PFNGLBINDTEXTUREPROC glad_glBindTexture = NULL;
PFNGLBINDVERTEXARRAYPROC glad_glBindVertexArray = NULL;
PFNGLBLENDFUNCPROC glad_glBlendFunc = NULL;
PFNGLBUFFERDATAPROC glad_glBufferData = NULL;
PFNGLCHECKFRAMEBUFFERSTATUSPROC glad_glCheckFramebufferStatus = NULL;
PFNGLCLEARPROC glad_glClear = NULL;
PFNGLCLEARCOLORPROC glad_glClearColor = NULL;
PFNGLCOMPILESHADERPROC glad_glCompileShader = NULL;
PFNGLCREATEPROGRAMPROC glad_glCreateProgram = NULL;
PFNGLCREATESHADERPROC glad_glCreateShader = NULL;
PFNGLDELETEBUFFERSPROC glad_glDeleteBuffers = NULL;
PFNGLDELETEFRAMEBUFFERSPROC glad_glDeleteFramebuffers = NULL;
PFNGLDELETEPROGRAMPROC glad_glDeleteProgram = NULL;
PFNGLDELETERENDERBUFFERSPROC glad_glDeleteRenderbuffers = NULL;
PFNGLDELETESHADERPROC glad_glDeleteShader = NULL;
PFNGLDELETETEXTURESPROC glad_glDeleteTextures = NULL;
PFNGLDELETEVERTEXARRAYSPROC glad_glDeleteVertexArrays = NULL;
PFNGLDEPTHFUNCPROC glad_glDepthFunc = NULL;
PFNGLDISABLEPROC glad_glDisable = NULL;
PFNGLDISABLEVERTEXATTRIBARRAYPROC glad_glDisableVertexAttribArray = NULL;
PFNGLDRAWELEMENTSPROC glad_glDrawElements = NULL;
PFNGLENABLEPROC glad_glEnable = NULL;
PFNGLENABLEVERTEXATTRIBARRAYPROC glad_glEnableVertexAttribArray = NULL;
PFNGLFRAMEBUFFERRENDERBUFFERPROC glad_glFramebufferRenderbuffer = NULL;
PFNGLFRAMEBUFFERTEXTURE2DPROC glad_glFramebufferTexture2D = NULL;
PFNGLGENBUFFERSPROC glad_glGenBuffers = NULL;
PFNGLGENFRAMEBUFFERSPROC glad_glGenFramebuffers = NULL;
PFNGLGENRENDERBUFFERSPROC glad_glGenRenderbuffers = NULL;
PFNGLGENTEXTURESPROC glad_glGenTextures = NULL;
PFNGLGENVERTEXARRAYSPROC glad_glGenVertexArrays = NULL;
PFNGLGETPROGRAMINFOLOGPROC glad_glGetProgramInfoLog = NULL;
PFNGLGETPROGRAMIVPROC glad_glGetProgramiv = NULL;
PFNGLGETSHADERINFOLOGPROC glad_glGetShaderInfoLog = NULL;
PFNGLGETSHADERIVPROC glad_glGetShaderiv = NULL;
PFNGLGETUNIFORMLOCATIONPROC glad_glGetUniformLocation = NULL;
PFNGLLINKPROGRAMPROC glad_glLinkProgram = NULL;
PFNGLRENDERBUFFERSTORAGEPROC glad_glRenderbufferStorage = NULL;
PFNGLSHADERSOURCEPROC glad_glShaderSource = NULL;
PFNGLTEXIMAGE2DPROC glad_glTexImage2D = NULL;
PFNGLTEXPARAMETERIPROC glad_glTexParameteri = NULL;
PFNGLUNIFORM1FPROC glad_glUniform1f = NULL;
PFNGLUNIFORM1IPROC glad_glUniform1i = NULL;
PFNGLUNIFORM2FPROC glad_glUniform2f = NULL;
PFNGLUNIFORM3FPROC glad_glUniform3f = NULL;
PFNGLUNIFORMMATRIX4FVPROC glad_glUniformMatrix4fv = NULL;
PFNGLUSEPROGRAMPROC glad_glUseProgram = NULL;
PFNGLVERTEXATTRIBPOINTERPROC glad_glVertexAttribPointer = NULL;
PFNGLVIEWPORTPROC glad_glViewport = NULL;


static void* glad_get_proc(const char *namez) {
#ifdef _WIN32
    void* p = (void*)wglGetProcAddress(namez);
    if (p == 0 || p == (void*)0x1 || p == (void*)0x2 || p == (void*)0x3) {
        static HMODULE lib = NULL;
        if (!lib) lib = LoadLibraryA("opengl32.dll");
        if (lib) p = (void*)GetProcAddress(lib, namez);
    }
    return p;
#else
    void* p = (void*)dlsym(RTLD_DEFAULT, namez);
    return p;
#endif
}

static void glad_load_gl(GLADloadproc loader) {
    glad_glActiveTexture = (PFNGLACTIVETEXTUREPROC)loader("glActiveTexture");
    glad_glAttachShader = (PFNGLATTACHSHADERPROC)loader("glAttachShader");
    glad_glBindBuffer = (PFNGLBINDBUFFERPROC)loader("glBindBuffer");
    glad_glBindFramebuffer = (PFNGLBINDFRAMEBUFFERPROC)loader("glBindFramebuffer");
    glad_glBindRenderbuffer = (PFNGLBINDRENDERBUFFERPROC)loader("glBindRenderbuffer");
    glad_glBindTexture = (PFNGLBINDTEXTUREPROC)loader("glBindTexture");
    glad_glBindVertexArray = (PFNGLBINDVERTEXARRAYPROC)loader("glBindVertexArray");
    glad_glBlendFunc = (PFNGLBLENDFUNCPROC)loader("glBlendFunc");
    glad_glBufferData = (PFNGLBUFFERDATAPROC)loader("glBufferData");
    glad_glCheckFramebufferStatus = (PFNGLCHECKFRAMEBUFFERSTATUSPROC)loader("glCheckFramebufferStatus");
    glad_glClear = (PFNGLCLEARPROC)loader("glClear");
    glad_glClearColor = (PFNGLCLEARCOLORPROC)loader("glClearColor");
    glad_glCompileShader = (PFNGLCOMPILESHADERPROC)loader("glCompileShader");
    glad_glCreateProgram = (PFNGLCREATEPROGRAMPROC)loader("glCreateProgram");
    glad_glCreateShader = (PFNGLCREATESHADERPROC)loader("glCreateShader");
    glad_glDeleteBuffers = (PFNGLDELETEBUFFERSPROC)loader("glDeleteBuffers");
    glad_glDeleteFramebuffers = (PFNGLDELETEFRAMEBUFFERSPROC)loader("glDeleteFramebuffers");
    glad_glDeleteProgram = (PFNGLDELETEPROGRAMPROC)loader("glDeleteProgram");
    glad_glDeleteRenderbuffers = (PFNGLDELETERENDERBUFFERSPROC)loader("glDeleteRenderbuffers");
    glad_glDeleteShader = (PFNGLDELETESHADERPROC)loader("glDeleteShader");
    glad_glDeleteTextures = (PFNGLDELETETEXTURESPROC)loader("glDeleteTextures");
    glad_glDeleteVertexArrays = (PFNGLDELETEVERTEXARRAYSPROC)loader("glDeleteVertexArrays");
    glad_glDepthFunc = (PFNGLDEPTHFUNCPROC)loader("glDepthFunc");
    glad_glDisable = (PFNGLDISABLEPROC)loader("glDisable");
    glad_glDisableVertexAttribArray = (PFNGLDISABLEVERTEXATTRIBARRAYPROC)loader("glDisableVertexAttribArray");
    glad_glDrawElements = (PFNGLDRAWELEMENTSPROC)loader("glDrawElements");
    glad_glEnable = (PFNGLENABLEPROC)loader("glEnable");
    glad_glEnableVertexAttribArray = (PFNGLENABLEVERTEXATTRIBARRAYPROC)loader("glEnableVertexAttribArray");
    glad_glFramebufferRenderbuffer = (PFNGLFRAMEBUFFERRENDERBUFFERPROC)loader("glFramebufferRenderbuffer");
    glad_glFramebufferTexture2D = (PFNGLFRAMEBUFFERTEXTURE2DPROC)loader("glFramebufferTexture2D");
    glad_glGenBuffers = (PFNGLGENBUFFERSPROC)loader("glGenBuffers");
    glad_glGenFramebuffers = (PFNGLGENFRAMEBUFFERSPROC)loader("glGenFramebuffers");
    glad_glGenRenderbuffers = (PFNGLGENRENDERBUFFERSPROC)loader("glGenRenderbuffers");
    glad_glGenTextures = (PFNGLGENTEXTURESPROC)loader("glGenTextures");
    glad_glGenVertexArrays = (PFNGLGENVERTEXARRAYSPROC)loader("glGenVertexArrays");
    glad_glGetProgramInfoLog = (PFNGLGETPROGRAMINFOLOGPROC)loader("glGetProgramInfoLog");
    glad_glGetProgramiv = (PFNGLGETPROGRAMIVPROC)loader("glGetProgramiv");
    glad_glGetShaderInfoLog = (PFNGLGETSHADERINFOLOGPROC)loader("glGetShaderInfoLog");
    glad_glGetShaderiv = (PFNGLGETSHADERIVPROC)loader("glGetShaderiv");
    glad_glGetUniformLocation = (PFNGLGETUNIFORMLOCATIONPROC)loader("glGetUniformLocation");
    glad_glLinkProgram = (PFNGLLINKPROGRAMPROC)loader("glLinkProgram");
    glad_glRenderbufferStorage = (PFNGLRENDERBUFFERSTORAGEPROC)loader("glRenderbufferStorage");
    glad_glShaderSource = (PFNGLSHADERSOURCEPROC)loader("glShaderSource");
    glad_glTexImage2D = (PFNGLTEXIMAGE2DPROC)loader("glTexImage2D");
    glad_glTexParameteri = (PFNGLTEXPARAMETERIPROC)loader("glTexParameteri");
    glad_glUniform1f = (PFNGLUNIFORM1FPROC)loader("glUniform1f");
    glad_glUniform1i = (PFNGLUNIFORM1IPROC)loader("glUniform1i");
    glad_glUniform2f = (PFNGLUNIFORM2FPROC)loader("glUniform2f");
    glad_glUniform3f = (PFNGLUNIFORM3FPROC)loader("glUniform3f");
    glad_glUniformMatrix4fv = (PFNGLUNIFORMMATRIX4FVPROC)loader("glUniformMatrix4fv");
    glad_glUseProgram = (PFNGLUSEPROGRAMPROC)loader("glUseProgram");
    glad_glVertexAttribPointer = (PFNGLVERTEXATTRIBPOINTERPROC)loader("glVertexAttribPointer");
    glad_glViewport = (PFNGLVIEWPORTPROC)loader("glViewport");
}

static int glad_gl_version = 0;

int gladLoadGLLoader(GLADloadproc loader) {
    if (loader == NULL) return 0;
    glad_load_gl(loader);
    glad_gl_version = 33;
    return glad_gl_version;
}

int gladLoadGL(void) {
    return gladLoadGLLoader(glad_get_proc);
}
