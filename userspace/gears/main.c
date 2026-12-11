#include <GL/gl.h>
#include <GL/glu.h>
#include <kyroolib.h>
#include <kyrovk.h>
#include <kyroos_gfx.h>
#include <math.h>

typedef struct { float x, y; } point;
typedef struct { point rim[81], bore[81]; int count; } gear;

static void build(gear *g, int teeth, float radius, float hole) {
    g->count = teeth * 4;
    for (int i = 0; i < g->count; i++) {
        float a = i * 6.283185307f / g->count;
        float c = cosf(a), s = sinf(a);
        float r = radius + ((i % 4 == 1 || i % 4 == 2) ? .13f : -.13f);
        g->rim[i] = (point){r*c, r*s};
        g->bore[i] = (point){hole*c, hole*s};
    }
    g->rim[g->count] = g->rim[0];
    g->bore[g->count] = g->bore[0];
}

static void vertex(point p, float z) { glVertex3f(p.x, p.y, z); }

static void draw(const gear *g, float x, float y, float angle, float r, float b, float c) {
    const float z = .21f;
    glLoadIdentity();
    glTranslatef(0, 0, -8);
    glRotatef(23, 1, 0, 0);
    glRotatef(-13, 0, 1, 0);
    glTranslatef(x, y, 0);
    glRotatef(angle, 0, 0, 1);
    glColor3f(r, b, c);
    glBegin(GL_QUAD_STRIP);
    for (int i = 0; i <= g->count; i++) {
        vertex(g->bore[i], z);
        vertex(g->rim[i], z);
    }
    glEnd();
    glColor3f(.45f*r, .45f*b, .45f*c);
    glBegin(GL_QUAD_STRIP);
    for (int i = g->count; i >= 0; i--) {
        vertex(g->bore[i], -z);
        vertex(g->rim[i], -z);
    }
    glEnd();

    glBegin(GL_QUADS);
    for (int i = 0; i < g->count; i++) {
        point a = g->rim[i], d = g->rim[i+1], u = g->bore[i], v = g->bore[i+1];
        float light = (i % 2) ? .66f : .38f;
        glColor3f(light*r, light*b, light*c);
        vertex(a,z); vertex(a,-z); vertex(d,-z); vertex(d,z);
        vertex(u,z); vertex(v,z); vertex(v,-z); vertex(u,-z);
    }
    glEnd();
}

#ifdef KYRO_MESA_SOFTPIPE
int osmesa_check(void);
#endif

int main(int argc, char **argv) {
#ifdef KYRO_MESA_SOFTPIPE
    if (argc == 2 && !strcmp(argv[1], "--check-gl")) return osmesa_check();
#else
    if (argc > 1 && !strcmp(argv[1], "--gallium")) {
        argv[1] = "galliumgears";
        execve("/bin/galliumgears", argv+1, environ);
        print("gears: could not start /bin/galliumgears\n");
        return 1;
    }
#endif
    if (argc > 1 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
        print("gears - KyroOS OpenGL demo. Press Q or Esc to exit. Use --gallium for Mesa softpipe, --bench for 24 frames or --long for 240.\n");
        return 0;
    }
    unsigned benchmark = argc != 2 ? 0 : !strcmp(argv[1],"--bench") ? 24 :
                         !strcmp(argv[1],"--long") ? 240 : 0;
    unsigned total = 0;
    if (argc == 2 && !strcmp(argv[1],"--check")) {
        const GLdouble id[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}, zero[16] = {0};
        const GLint viewport[4] = {5,7,640,480};
        double x,y,z,a,b,c;
        if (!gluProject(.25,-.5,0,id,id,viewport,&x,&y,&z) ||
            x != 405 || y != 127 || z != .5 ||
            !gluUnProject(x,y,z,id,id,viewport,&a,&b,&c) ||
            a != .25 || b != -.5 || c != 0 ||
            gluUnProject(x,y,z,zero,id,viewport,&a,&b,&c)) return 1;
        print("Mesa GLU: projection round trip passed\n");
        return 0;
    }
    if (glInitKyroOS()) {
        print("gears: framebuffer or depth buffer unavailable\n");
        return 1;
    }
#ifndef KYRO_MESA_SOFTPIPE
    gfx_discard_after_swap(true);
#endif
    unsigned w = gfx_get_width(), h = gfx_get_height();
    glViewport(0, 0, w, h);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    gluPerspective(46, (double)w / h, .1, 100);
    glMatrixMode(GL_MODELVIEW);
    glEnable(GL_DEPTH_TEST);
    glClearColor(.035f, .05f, .09f, 1);
    gear large, small;
    build(&large, 20, 1.65f, .52f);
    build(&small, 10, .825f, .29f);
    uint64_t start = get_ticks(), last = start, sample = start;
    unsigned frames = 0, fps = 0;
    gfx_event_t ev;
#ifdef KYRO_MESA_SOFTPIPE
    print("gears: Mesa Gallium softpipe ready\n");
#else
    const kg_info *gpu = kyrovk_gpu();
    if (gpu && gpu->type == KG_DEVICE_VIRGL) print("gears: VirGL GPU ready\n");
    else print(gpu ? "gears: Vulkan GPU ready\n" : "gears: software GL ready\n");
#endif
    for (;;) {
        while (gfx_poll_event(&ev) > 0) {
            if (ev.type == GFX_EVENT_KEY_DOWN &&
                (ev.data1 == 'q' || ev.data1 == 'Q' || ev.data1 == 27 || ev.data1 == 3)) {
                glClear(GL_COLOR_BUFFER_BIT);
                glFlush();
                glSwapBuffers();
                print("\033[2J\033[Hgears: stopped\n");
                return 0;
            }
        }
        uint64_t now = get_ticks();
        float angle = (float)((now-start) % 600) * .6f;
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        draw(&large, -.65f, -.55f, angle, .96f, .23f, .12f);
        draw(&small, 1.85f, -.55f, -2*angle-9, .22f, .85f, .41f);
        draw(&small, -.65f, 1.95f, -2*angle+9, .23f, .54f, 1);
        frames++;
        if (now - sample >= 100) {
            fps = frames * 100 / (now - sample);
            sample = now;
            frames = 0;
        }
        char label[96];
        snprintf(label, sizeof(label), "KyroOS GL   %u fps   %u ms    Q / Esc to quit", fps, (unsigned)(now-last)*10);
        glFlush();
        gfx_draw_string(14, 12, label, 0xffeff5ff, 0);
        glSwapBuffers();
        if (benchmark && ++total == benchmark) {
            unsigned ticks = (unsigned)(get_ticks()-start);
            printf("GEARS_BENCH %ux%u frames=%u ticks=%u fps_x100=%u gpu_frames=%u\n",
                   w,h,total,ticks,ticks ? total*10000/ticks : 0,kyrovk_completed());
            print_flush();
            return 0;
        }
        last = now;
        if (!benchmark && get_ticks() == now) sleep_ms(10);
    }
}
