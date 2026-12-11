#define GL_GLEXT_PROTOTYPES 1
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/osmesa.h>
#include <stdio.h>

static int attach_shader(GLuint program, GLenum kind, const char *source)
{
    GLint compiled;
    GLuint shader = glCreateShader(kind);
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled) {
        glAttachShader(program, shader);
    } else {
        char log[512];
        glGetShaderInfoLog(shader, sizeof(log), NULL, log);
        fprintf(stderr, "Mesa shader compilation failed: %s\n", log);
    }
    glDeleteShader(shader);
    return compiled;
}

int osmesa_check(void)
{
    static unsigned char pixels[64 * 64 * 4];
    OSMesaContext context = OSMesaCreateContextExt(OSMESA_RGBA, 24, 0, 0, NULL);
    if (!context) return 1;
    int pass = 0;
    if (!OSMesaMakeCurrent(context, pixels, GL_UNSIGNED_BYTE, 64, 64)) goto done;
    printf("GL_RENDERER=%s GL_VERSION=%s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
    glViewport(0, 0, 64, 64);
    glClearColor(0, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    GLuint program = glCreateProgram();
    if (!attach_shader(program, GL_VERTEX_SHADER,
                       "#version 120\nvoid main() { gl_Position = gl_Vertex; }") ||
        !attach_shader(program, GL_FRAGMENT_SHADER,
                       "#version 120\nvoid main() { gl_FragColor = vec4(1,0,0,1); }")) goto done;
    glLinkProgram(program);
    GLint linked;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) goto done;
    glUseProgram(program);
    glBegin(GL_TRIANGLES);
    glVertex2f(-0.8f, -0.8f);
    glVertex2f(0.8f, -0.8f);
    glVertex2f(0, 0.8f);
    glEnd();
    glFinish();
    unsigned char center[4];
    glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, center);
    pass = glGetError() == GL_NO_ERROR && center[0] == 255 && !center[1] &&
           !center[2] && center[3] == 255 && !pixels[0] && !pixels[1] &&
           pixels[2] == 255 && pixels[3] == 255;
    glUseProgram(0);
    glDeleteProgram(program);
done:
    OSMesaDestroyContext(context);
    puts(pass ? "OSMESA: PASS" : "OSMESA: FAIL");
    return !pass;
}
