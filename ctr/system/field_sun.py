"""Attach the outdoor clock and light snapshot to generated overlay code."""
from pathlib import Path
import sys

HEADER = '#include "pica/field_sun.h"\n'


def once(s, before, after):
    if s.count(before) != 1:
        raise ValueError(f"Missing or duplicate field light hook {before!r}")
    return s.replace(before, after)


def translated(s, name):
    if HEADER in s:
        return s
    if name == "fieldmap.c":
        locate = "        value = ZONEDATA_GetAreaLightType(fieldMap->areaData);"
        s = once(s, locate, locate + """
        ctr_field_location(ZONEDATA_GetAreaInnerOuter(fieldMap->areaData));""")
        reflect = "    FIELD_LIGHT_Reflect(fieldMap->light, 0);"
        s = once(s, reflect, reflect + """
    {
        VecFx32 eye, target;
        G3D_CAMERA_GetEye(fieldMap->g3dCamera, &eye);
        G3D_CAMERA_GetCamTarget(fieldMap->g3dCamera, &target);
        ctr_field_camera(eye.x-target.x, eye.y-target.y, eye.z-target.z);
    }""")
    elif name == "field_light.c":
        create = "    return light;"
        s = once(s, create, """    ctr_field_clock(seconds, season, TIMEZONE_GetLight(season, 0),
                    TIMEZONE_GetLight(season, 3));
""" + create)
        delete = "void FIELD_LIGHT_Delete(FieldLight *light)\n{"
        s = once(s, delete, delete + "\n    ctr_field_end();")
        update = "    light->lastSeconds = seconds;"
        s = once(s, update, update + "\n    ctr_field_seconds(seconds);")
        reflect = "void FIELD_LIGHT_Reflect(FieldLight *light, int force)\n{"
        s = once(s, reflect, reflect + """
    if (light->active && light->mode == FIELD_LIGHT_MODE_FOLLOW &&
        light->keyframeCount && light->current.slotUsed[0]) {
        const FieldLightKeyframe *key = &light->current;
        ctr_field_lights(key->slotColor[0], key->fogColor,
                         key->slotDir[0].x, key->slotDir[0].y, key->slotDir[0].z);
    } else ctr_field_end();""")
    else:
        raise ValueError(name)
    return HEADER + s


def configure(s):
    if "/system/field_sun.py" in s:
        return s
    anchor = "        set_source_files_properties(${copy} PROPERTIES"
    return once(s, anchor, """        if(rel STREQUAL "src/game/ov021/field_light.c" OR rel STREQUAL "src/game/ov021/fieldmap.c")
            add_custom_command(OUTPUT ${copy} APPEND
                COMMAND ${Python3_EXECUTABLE} ${CTR_ROOT}/system/field_sun.py --generated ${copy}
                DEPENDS ${CTR_ROOT}/system/field_sun.py)
        endif()
""" + anchor)


def patch(root):
    cmake = root / "cmake/overlays.cmake"
    cmake.write_text(configure(cmake.read_text()))
    hw = root / "engine/g3d/hw3d.c"
    s = hw.read_text()
    if "    ctr_field_end();" not in s:
        anchor = "    render_frame();\n    ctr_battler_reset();"
        hw.write_text(once(s, anchor, anchor + "\n    ctr_field_end();"))


if __name__ == "__main__":
    if sys.argv[1] == "--generated":
        path = Path(sys.argv[2])
        path.write_text(translated(path.read_text(), path.name))
    else:
        patch(Path(sys.argv[1]))
