#include <kyrovk.h>
#include <kyroolib.h>
#include <kyroos_gfx.h>
#include <display.h>
#include <errno.h>

static int available = -1;
static kg_info info;
static kg_frame frame;
static kg_draw *draws;
static kg_vertex *vertices;
static uint32_t *zbuffer;
static bool recording;
static unsigned completed;

static long control(unsigned op, void *data, size_t arg) {
    return (long)_syscall6(SYS_DISPLAY_CTL,op,(uintptr_t)data,arg,0,0,0);
}

const kg_info *kyrovk_gpu(void) {
    if (available < 0) {
        available = control(DISPLAY_GPU_INFO,&info,0) == 0;
        info.name[sizeof(info.name)-1] = 0;
    }
    return available ? &info : NULL;
}

unsigned kyrovk_completed(void) { return completed; }

bool kyrovk_begin(uint32_t color) {
    uint32_t w = gfx_get_width(), h = gfx_get_height();
    if (!kyrovk_gpu() || !w || !h || w > KG_WIDTH || h > KG_HEIGHT) return false;
    if (!draws) draws = malloc(KG_MAX_DRAWS*sizeof(*draws));
    if (!vertices) vertices = malloc(KG_MAX_VERTICES*sizeof(*vertices));
    if (!draws || !vertices) return false;
    frame = (kg_frame){.width=w,.height=h,.clear=color};
    recording = true;
    zbuffer = NULL;
    return true;
}

bool kyrovk_depth(uint32_t *depth, uint32_t clear) {
    if (recording && !frame.vertices && clear == UINT32_MAX) {
        zbuffer = depth;
        return true;
    }
    kyrovk_cpu();
    return false;
}

// On raw buffer access, overflow or a lost host, materialize all prior draws
// in order before returning control to the CPU caller.
void kyrovk_cpu(void) {
    if (!recording) return;
    recording = false;
    kyrovk_fill(gfx_get_buffer(),(size_t)(gfx_get_pitch()/4)*frame.height,frame.clear);
    if (zbuffer) kyrovk_fill(zbuffer,(size_t)frame.width*frame.height,UINT32_MAX);
    uint32_t *fb = gfx_get_buffer();
    unsigned idx = 0;
    for (unsigned i=0; i<frame.draws; i++) {
        unsigned end = idx + draws[i].count;
        if (draws[i].mode == KG_GRADIENT) {
            kyrovk_gradient(frame.clear,frame.dx,frame.dy);
            idx = end;
        } else if (draws[i].mode == KG_LINES) {
            for (; idx<end; idx+=2) {
                kg_vertex a = vertices[idx], b = vertices[idx+1];
                gfx_draw_line((int)a.x,(int)a.y,(int)b.x,(int)b.y,a.color);
            }
        } else if (draws[i].mode == KG_POINTS) {
            for (; idx<end; idx++) {
                kg_vertex v = vertices[idx];
                uint32_t *dst = fb + (size_t)v.y*(gfx_get_pitch()/4) + (unsigned)v.x;
                unsigned a = v.color >> 24;
                uint32_t rgb = 0;
                for (int shift=0; shift<24; shift+=8)
                    rgb |= ((((v.color>>shift)&255)*a + ((*dst>>shift)&255)*(255-a)+127)/255)<<shift;
                *dst = 0xff000000u | rgb;
            }
        } else {
            for (; idx<end; idx+=3) {
                VkVertex3D tri[3];
                memcpy(tri,vertices+idx,sizeof tri);
                kyrovk_triangle(tri,tri+1,tri+2,draws[i].mode == KG_DEPTH ? zbuffer : NULL,true);
            }
        }
    }
}

static kg_vertex *reserve(unsigned mode, unsigned n) {
    if (!recording) return NULL;
    bool split = !frame.draws || draws[frame.draws-1].mode != mode;
    if (n > KG_MAX_VERTICES-frame.vertices || (split && frame.draws == KG_MAX_DRAWS)) {
        kyrovk_cpu();
        return NULL;
    }
    if (split) draws[frame.draws++] = (kg_draw){mode,0};
    draws[frame.draws-1].count += n;
    frame.vertices += n;
    return vertices + frame.vertices - n;
}

bool kyrovk_line(int x, int y, int x1, int y1, uint32_t color) {
    if (x==x1 && y==y1) return false;
    kg_vertex *v = reserve(KG_LINES,2);
    if (!v) return false;
    v[0] = (kg_vertex){x+.5f,y+.5f,0,color};
    v[1] = (kg_vertex){x1+.5f,y1+.5f,0,color};
    return true;
}

void kyrovk_gradient(uint32_t color, uint32_t dx, uint32_t dy) {
    unsigned w = gfx_get_width(), h = gfx_get_height();
    kg_vertex *v = reserve(KG_GRADIENT,3);
    if (v) {
        frame.dx = dx;
        frame.dy = dy;
        v[0] = (kg_vertex){0,0,0,color};
        v[1] = (kg_vertex){2*w,0,0,color};
        v[2] = (kg_vertex){0,2*h,0,color};
        return;
    }
    uint32_t *pixels = gfx_get_buffer();
    if (!pixels) return;
    for (unsigned y=0;y<h;y++) {
        for (unsigned x=0;x<w;x++) {
            uint32_t rgb = color & 0xff000000u;
            for (int bit=0; bit<24; bit+=8)
                rgb |= (((color>>bit) + x*(dx>>bit) + y*(dy>>bit)) & 255u) << bit;
            pixels[y*(gfx_get_pitch()/4)+x] = rgb;
        }
    }
}

bool kyrovk_point(unsigned x, unsigned y, uint32_t color) {
    kg_vertex *v = reserve(KG_POINTS,1);
    if (!v) return false;
    *v = (kg_vertex){x+.5f,y+.5f,0,color};
    return true;
}

bool kyrovk_rect(int x, int y, int right, int bottom, uint32_t color) {
    kg_vertex *v = reserve(KG_FLAT,6);
    if (!v) return false;
    v[0] = v[3] = (kg_vertex){x,y,0,color};
    v[1] = (kg_vertex){x,bottom,0,color};
    v[2] = v[4] = (kg_vertex){right,bottom,0,color};
    v[5] = (kg_vertex){right,y,0,color};
    return true;
}

bool kyrovk_enqueue(const VkVertex3D *a, const VkVertex3D *b, const VkVertex3D *c,
                    uint32_t *depth, bool normalized) {
    if (!recording) return false;
    if (depth && depth != zbuffer) {
        kyrovk_cpu();
        return false;
    }
    kg_vertex *v = reserve(depth ? KG_DEPTH : KG_FLAT,3);
    if (!v) return false;
    const VkVertex3D *src[] = {a,b,c};
    for (unsigned i=0; i<3; i++)
        v[i] = (kg_vertex){src[i]->x,src[i]->y,normalized ? src[i]->z : src[i]->z/65536.f,
                           normalized ? src[i]->color : a->color};
    return true;
}

bool kyrovk_finish(uint32_t *buffer) {
    if (!recording) return false;
    kg_request r = {frame,draws,vertices};
    long rc = control(DISPLAY_GPU_SUBMIT,&r,0);
    if (!rc) {
        uint64_t start = get_ticks();
        do {
            rc = control(DISPLAY_GPU_READ,buffer,gfx_get_pitch());
            if (!rc) {
                recording = false;
                if (++completed == 1)
                    print(info.type == KG_DEVICE_VIRGL ? "VirGL: first GPU frame complete\n"
                                                       : "KyroVK: first GPU frame complete\n");
                return true;
            }
            if (rc != -EAGAIN) break;
            for (int i=0;i<64;i++) __asm__ volatile("pause");
        } while (get_ticks()-start < 100);
    }
    if (rc != -EBUSY && rc != -EOPNOTSUPP) {
        available = 0;
        print("GPU submission failed, continuing on CPU\n");
    }
    kyrovk_cpu();
    return false;
}
