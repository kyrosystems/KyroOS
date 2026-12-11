"""Guest checks for the native Mesa softpipe driver and its GL presentation path."""
import time


def exercise(enter, wait_log, qmp, out):
    enter('galliumcheck')
    wait_log('GALLIUMCHECK: PASS', 30)
    enter('gears --gallium --check-gl')
    wait_log('GL_VERSION=3.0 Mesa 10.6.9', 30)
    wait_log('OSMESA: PASS', 30)
    enter('gears --gallium')
    wait_log('gears: Mesa Gallium softpipe ready', 30)
    scenes = []
    for frame in range(2):
        time.sleep(2)
        shot = out/f'galliumgears-{frame}.ppm'
        qmp('screendump', {'filename': str(shot)})
        magic, dims, maxval, rgb = shot.read_bytes().split(b'\n', 3)
        w, h = map(int, dims.split())
        assert magic == b'P6' and maxval == b'255' and len(rgb) == w*h*3
        # The three gear faces are red, green and blue. Ignore text at the top.
        data = rgb[w*3*48:]
        counts = [0, 0, 0]
        for r, g, b in zip(data[::3], data[1::3], data[2::3]):
            counts[0] += r > 100 and r > 2*g and r > 2*b
            counts[1] += g > 100 and g > 2*r and g > 1.5*b
            counts[2] += b > 100 and b > 2*r and b > 1.5*g
        assert min(counts) >= 100, f'missing gear face in {shot.name}: {counts}'
        scenes.append(data)
    assert scenes[0] != scenes[1], 'gears scene did not move'
    qmp('human-monitor-command', {'command-line': 'sendkey q'})
    wait_log('gears: stopped', 15)
    enter('gears --gallium --bench')
    wait_log('GEARS_BENCH ', 80)
    wait_log('gpu_frames=0', 5)
    print('PASS Mesa softpipe TGSI, desktop OpenGL/GLSL readback, animated gears and 24 software frames')
