"""Batch each cell's GX writes and specialize its two fixed projections."""
from pathlib import Path
import re
import sys


def batch_setup(source):
    """Keep the source's scale and translation expressions and original fallback."""
    for shadow, start, finish in (
        (0, "        angle = pose.rot + (work->rotate.z >> 12);", "        G3_StoreMtx(29);"),
        (1, "        G3_Translate(work->position.x +", "        G3_StoreMtx(30);"),
    ):
        if source.count(start)!=1 or source.count(finish)!=1:
            raise ValueError("MCSS setup boundaries changed")
        begin = source.index(start)
        end = source.index(finish, begin) + len(finish)
        old = source[begin:end]
        commands = re.findall(r"G3_(\w+)\(([^;]*)\);", old)
        names = ["Translate","RotZ","Scale","StoreMtx"]
        if shadow:
            names = ["Translate","RotX","Translate","RotZ","RotZ","Scale","StoreMtx"]
        if [op for op,args in commands] != names or commands[-3][1]!="sinRot, cosRot":
            raise ValueError("MCSS matrix command sequence changed")
        tx = commands[2 if shadow else 0][1]
        scale = commands[-2][1].rstrip()
        if not tx.endswith(", 0") or not scale.endswith("0x1000"):
            raise ValueError("MCSS transformation no longer planar")
        scale = scale[:-6].rstrip().removesuffix(",")
        args = f"{tx[:-3]},\n                {scale}, sinRot, cosRot"
        init = ""
        done = ""
        if shadow:
            def trig(idx, axis):
                return commands[idx][1].replace("sinIdx", f"(work->shadowRot{axis} >> 4)")
            args += ",\n                " + commands[0][1] + ",\n                " + trig(1,"X") + ",\n                " + trig(3,"Z")
        else:
            # These locals are also inputs to shadow setup and the cell walk.
            init = '''            angle = pose.rot + (work->rotate.z >> 12);
            sinIdx = angle >> 4;
            cosRot = FX_SinCosTable_[sinIdx * 2 + 1];
            sinRot = -FX_SinCosTable_[sinIdx * 2];
'''
            done = "                flip = work->scale.x < 0;\n"
        label = f"ctr_pose_done_{shadow}"
        code = f'''        if (CTR_CADENCE_ACTIVE && CTR_CELL_ACTIVE) {{
{init}            const CtrPoseSetup setup = {{
                {args}
            }};
            if (ctr_pose_setup(&setup, {shadow})) {{
{done}                goto {label};
            }}
        }}
{old}
{label}: ;'''
        source = source[:begin] + code + source[end:]
    return source


def batch_cells(source):
    if 'system/cells/packet.h' in source:
        return source
    source = batch_setup(source)
    # The two LookAt calls for each actor usually repeat the same world
    # camera and billboard camera. Keep the live SDK load on both paths.
    camera = "    G3i_LookAt_(camPos, camUp, target, 1, mtx);"
    if source.count(camera) != 1:
        raise ValueError("MCSS camera helper changed")
    source = source.replace(camera, """    if (CTR_TEMPO_ACTIVE && !mtx) {
        extern void G3_LoadMtx43(const void *);
        _Static_assert(sizeof(VecFx32)==12 && sizeof(MtxFx43)==48,"MCSS camera layout");
        MtxFx43 view;
        int hit=ctr_cell_camera(camPos,camUp,target,&view,0);
        if (hit>0) {
            REG_MTX_MODE=2;
            G3_LoadMtx43(&view);
            return;
        }
        if (hit==0) {
            G3i_LookAt_(camPos,camUp,target,1,&view);
            ctr_cell_camera(camPos,camUp,target,&view,1);
            return;
        }
    }
""" + camera)
    projection = """    if (ortho != 0) {
        G3i_OrthoW_(6 << 16, -6 << 16, -8 << 16, 8 << 16, 0x1000,
                      (sys->flags.bits.nearDepthRange ? 0x200 : 0x400) << 12, 0x1000, 1, 0);
        REG_MTX_MODE = 2;
    }"""
    if source.count(projection) != 1:
        raise ValueError("MCSS projection parameters changed")
    source = source.replace(projection, projection.replace(
        'if (ortho != 0)', 'if (ortho != 0 && !(CTR_CREST_ACTIVE && CTR_CELL_ACTIVE &&\n'
                           '                        ctr_cell_ortho(sys->flags.bits.nearDepthRange)))'))
    # Build the packet from the same expressions as the original register
    # writes. No calls that can read a GX result are allowed inside it.
    begin = source.index('    REG_MTX_RESTORE = 0x1d;', source.index('#define ST(x)'))
    end = source.index('    if (ortho == 0) {', begin)
    old = source[begin:end]
    ops = {'MTX_MODE': 0x10, 'MTX_RESTORE': 0x14, 'TEXPLTT_BASE': 0x2b,
           'POLYGON_ATTR': 0x29, 'BEGIN_VTXS': 0x40, 'TEXCOORD': 0x22, 'END_VTXS': 0x41}
    code, pairs = re.subn(r'REG_VTX_16 = (0[xX][0-9a-fA-F]+|0);\n +REG_VTX_16 = 0;',
                          r'ctr_cell_vertex(&packet, \1);', old)
    code, singles = re.subn(r'REG_(\w+) = ([^\n;]+);',
                            lambda m: f'ctr_cell_single(&packet, {ops[m[1]]:#x}, {m[2]});', code)
    code, triples = re.subn(r'G3_(Translate|Scale)\(',
                            lambda m: 'ctr_cell_three(&packet, ' + ('0x1c' if m[1]=='Translate' else '0x1b') + ', ', code)
    code = code.replace('G3_RotZ(', 'ctr_cell_rotation(&packet, ')
    if (pairs != 8 or singles != 21 or triples != 12 or code.count('ctr_cell_rotation(') != 2
            or 'REG_' in code or 'G3_' in code or 'for (' in code or 'while (' in code):
        raise ValueError(f'Unexpected MCSS cell body {pairs}, {singles}, {triples}')
    # Include both sides of branches in this conservative bound.
    if 3*pairs + 2*singles + 4*triples + 2*10 > 144:
        raise ValueError('Cell command buffer too small')
    # No externally visible writes were made if submit declines. The flip
    # branch modifies the local texture origin, so restore it on fallback.
    fast = '''    CtrCellPacket packet;
    if (CTR_CELL_ACTIVE && flip <= 1) {
        const unsigned shadow = !work->flags.bits.shadowVanishFlag && alpha != 0;
        const fx32 origin = flip ? 0x200000 - s - width : s;
        const int rot = pose->rot >> 4;
        const CtrCellDraw cell = {
            x, y, width, height,
            (work->cellCtrl.anim->frames[*frameIndex].cells[cellId].ofsX + pose->ofsX) * 256,
            -(work->cellCtrl.anim->frames[*frameIndex].cells[cellId].ofsY + pose->ofsY) * 256,
            pose->sx, pose->sy, -FX_SinCosTable_[rot * 2], FX_SinCosTable_[rot * 2 + 1],
            *depth, flip, shadow, (work->flags.bits.alpha << 16) | 0xc0 | (polyId << 24),
            work->plttProxy.vramAddr[0] >> (4 - (work->plttProxy.fmt == 2)),
            (alpha << 16) | 0x010000C0,
            shadow ? shadowPltt->vramAddr[0] >> (4 - (shadowPltt->fmt == 2)) : 0,
            {ST(origin) | (ST(t) << 16), ST(origin) | (ST(t + height) << 16),
             ST(origin + width) | (ST(t + height) << 16), ST(origin + width) | (ST(t) << 16)}
        };
        if (ctr_cell_draw(&cell)) goto ctr_cell_done;
    }
    packet.count = 0;
    const fx32 original_s = s;
''' + code + '''    if (!ctr_cell_submit(packet.words, packet.count)) {
        s = original_s;
''' + ''.join('    ' + line if line.strip() else line for line in old.splitlines(True)) + '''    }

'''
    fast += 'ctr_cell_done: ;\n'
    return '#include "system/cells/packet.h"\n' + source[:begin] + fast + source[end:]


def patch(root):
    for path, name in (('sdk/dsmem.c', 'window'), ('engine/g3d/hw3d.c', 'submit'),
                       ('sdk/cp.c', 'divider')):
        target = root / path
        src = target.read_text()
        header = f'#include "system/cells/{name}.inc"'
        if header not in src:
            if name == 'window' and 'CTR fastptr:' not in src:
                raise ValueError('Apply gamefast before the cell batcher')
            target.write_text(src + '\n' + header + '\n')


if __name__ == '__main__':
    patch(Path(sys.argv[1]))
