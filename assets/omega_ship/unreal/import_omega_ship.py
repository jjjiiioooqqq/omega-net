"""Import the Omega capital ship into Unreal Engine 5 and stage the concept shot.

Run inside the Unreal Editor with the "Python Editor Script Plugin" enabled:

    Tools > Execute Python Script...  ->  assets/omega_ship/unreal/import_omega_ship.py
    (File > Execute Python Script... in UE 5.0 and earlier)

or from the Output Log's Python console:

    py "C:/path/to/omega-net/assets/omega_ship/unreal/import_omega_ship.py"

It reads the folder written by ``build_omega_ship.py --export`` (``../export``, else ``../output/export``, or
the ``OMEGA_EXPORT_DIR`` environment variable) and

1. imports the textures (normal map flipped to DirectX green, ORM as linear masks),
2. imports ``SM_OmegaShip_Hull`` / ``SM_OmegaShip_Glass`` (static meshes, metres -> cm, Nanite on the hull),
3. builds three master materials (armour plating, emissive, reactor glass) and one material instance per
   Blender material slot, using the colours stored in ``omega_manifest.json``, and assigns them by slot name,
4. spawns the ship, its key and fill lights, a thin-atmosphere planet (SkyAtmosphere), a post-process volume
   and a CineCamera that reproduces the concept framing.

Blender -> Unreal axes: Unreal (x, y, z) = Blender (x, -y, z), in centimetres.  The ship's bow points along +X.
Everything spawned is labelled ``Omega_*`` and removed again when the script is re-run.
"""
import json
import math
import os
import re

import unreal

# ----------------------------------------------------------------------------- settings

DEST = "/Game/OmegaShip"            # content folder for the imported assets
SPAWN_SCENE = True                  # also place the ship, lights, planet and camera in the open level
SUN_LUX = 10.0                      # key light (lux); Blender's sun energy maps onto this
PLANET_SUN_LUX = 40.0               # lights only the SkyAtmosphere: raise for a brighter limb, lower if it blooms
EXPOSURE_EV100 = 2.6                # fixed exposure for the shot
EMISSIVE_BOOST = 1.5                # extra punch for windows / reactor glow under Unreal's tone mapper
GLASS_OPACITY = 0.18


def _export_dir():
    env = os.environ.get("OMEGA_EXPORT_DIR")
    if env:
        return env
    try:
        here = os.path.dirname(os.path.abspath(__file__))
    except NameError:               # pasted into the console: fall back to the working directory
        here = os.getcwd()
    for rel in (("..", "export"), ("..", "output", "export")):     # committed export, then a fresh build
        cand = os.path.normpath(os.path.join(here, *rel))
        if os.path.isfile(os.path.join(cand, "omega_manifest.json")):
            return cand
    return os.path.normpath(os.path.join(here, "..", "export"))


EXPORT_DIR = _export_dir()
TOOLS = unreal.AssetToolsHelpers.get_asset_tools()
MEL = unreal.MaterialEditingLibrary
EAL = unreal.EditorAssetLibrary


def log(msg):
    unreal.log(f"[omega] {msg}")


# ----------------------------------------------------------------------------- helpers

def ue_point(p):
    """Blender metres -> Unreal centimetres (y flipped)."""
    return unreal.Vector(p[0] * 100.0, -p[1] * 100.0, p[2] * 100.0)


def ue_dir(d):
    return unreal.Vector(d[0], -d[1], d[2])


def color8(rgb, gamma=True):
    """Linear 0..1 colour -> unreal.Color (sRGB bytes)."""
    def enc(c):
        c = max(0.0, min(1.0, c))
        if gamma:
            c = 12.92 * c if c <= 0.0031308 else 1.055 * c ** (1.0 / 2.4) - 0.055
        return int(round(c * 255))
    return unreal.Color(r=enc(rgb[0]), g=enc(rgb[1]), b=enc(rgb[2]), a=255)


def run_import(filename, dest_path, name=None, options=None):
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", filename)
    task.set_editor_property("destination_path", dest_path)
    if name:
        task.set_editor_property("destination_name", name)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("automated", True)
    task.set_editor_property("save", True)
    if options is not None:
        task.set_editor_property("options", options)
    TOOLS.import_asset_tasks([task])
    return [EAL.load_asset(p) for p in task.get_editor_property("imported_object_paths")]


def first_of(assets, cls):
    for a in assets:
        if isinstance(a, cls):
            return a
    return None


def get_or_create(name, folder, cls, factory):
    path = f"{folder}/{name}"
    if EAL.does_asset_exist(path):
        return EAL.load_asset(path)
    return TOOLS.create_asset(name, folder, cls, factory)


# ----------------------------------------------------------------------------- textures

def import_textures():
    folder = os.path.join(EXPORT_DIR, "textures")
    tex = {}
    for key, fname in (("base", "T_OmegaHull_BaseColor.png"), ("orm", "T_OmegaHull_ORM.png"),
                       ("normal", "T_OmegaHull_Normal.png")):
        t = first_of(run_import(os.path.join(folder, fname), f"{DEST}/Textures"), unreal.Texture2D)
        if t is None:
            raise RuntimeError(f"could not import {fname}")
        if key == "normal":
            t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
            t.set_editor_property("srgb", False)
            t.set_editor_property("flip_green_channel", True)     # Blender writes OpenGL (+Y) normal maps
        elif key == "orm":
            t.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
            t.set_editor_property("srgb", False)
        EAL.save_loaded_asset(t)
        tex[key] = t
    log(f"textures imported: {sorted(tex)}")
    return tex


# ----------------------------------------------------------------------------- meshes

def fbx_options(nanite):
    ui = unreal.FbxImportUI()
    ui.set_editor_property("import_mesh", True)
    ui.set_editor_property("import_as_skeletal", False)
    ui.set_editor_property("import_materials", False)
    ui.set_editor_property("import_textures", False)
    ui.set_editor_property("import_animations", False)
    ui.set_editor_property("mesh_type_to_import", unreal.FBXImportType.FBXIT_STATIC_MESH)
    data = ui.get_editor_property("static_mesh_import_data")
    data.set_editor_property("combine_meshes", True)
    data.set_editor_property("auto_generate_collision", False)
    data.set_editor_property("generate_lightmap_u_vs", False)
    data.set_editor_property("normal_import_method", unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS)
    data.set_editor_property("convert_scene", True)
    data.set_editor_property("import_uniform_scale", 1.0)
    try:
        data.set_editor_property("build_nanite", nanite)
    except Exception:                                  # older engine: Nanite is enabled afterwards
        pass
    return ui


def import_mesh(name, nanite):
    path = os.path.join(EXPORT_DIR, f"{name}.fbx")
    mesh = first_of(run_import(path, f"{DEST}/Meshes", name, fbx_options(nanite)), unreal.StaticMesh)
    if mesh is None:
        raise RuntimeError(f"could not import {path}")
    if nanite:
        try:
            settings = mesh.get_editor_property("nanite_settings")
            settings.set_editor_property("enabled", True)
            mesh.set_editor_property("nanite_settings", settings)
        except Exception as exc:
            unreal.log_warning(f"[omega] Nanite not enabled on {name}: {exc}")
    log(f"mesh imported: {mesh.get_path_name()}")
    return mesh


# ----------------------------------------------------------------------------- materials

def new_material(name):
    folder = f"{DEST}/Materials"
    mat = get_or_create(name, folder, unreal.Material, unreal.MaterialFactoryNew())
    MEL.delete_all_material_expressions(mat)
    return mat


def expr(mat, cls, x, y, **props):
    e = MEL.create_material_expression(mat, cls, x, y)
    for k, v in props.items():
        e.set_editor_property(k, v)
    return e


def scalar(mat, name, value, x, y):
    return expr(mat, unreal.MaterialExpressionScalarParameter, x, y, parameter_name=name, default_value=value)


def vector(mat, name, rgb, x, y):
    return expr(mat, unreal.MaterialExpressionVectorParameter, x, y, parameter_name=name,
                default_value=unreal.LinearColor(rgb[0], rgb[1], rgb[2], 1.0))


def multiply(mat, a, a_out, b, b_out, x, y):
    m = expr(mat, unreal.MaterialExpressionMultiply, x, y)
    MEL.connect_material_expressions(a, a_out, m, "A")
    MEL.connect_material_expressions(b, b_out, m, "B")
    return m


def build_hull_master(tex):
    """Tiled armour plates: BaseColor x Tint, ORM (R = AO, G = roughness), normal map, metallic."""
    m = new_material("M_OmegaHull")
    MP = unreal.MaterialProperty
    base = expr(m, unreal.MaterialExpressionTextureSampleParameter2D, -900, -300, parameter_name="BaseColorTex",
                texture=tex["base"])
    tint = vector(m, "Tint", (0.46, 0.445, 0.42), -900, -60)
    MEL.connect_material_property(multiply(m, base, "RGB", tint, "", -500, -200), "", MP.MP_BASE_COLOR)
    orm = expr(m, unreal.MaterialExpressionTextureSampleParameter2D, -900, 120, parameter_name="ORMTex",
               texture=tex["orm"], sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
    rough = scalar(m, "RoughnessScale", 1.0, -900, 360)
    MEL.connect_material_property(multiply(m, orm, "G", rough, "", -500, 150), "", MP.MP_ROUGHNESS)
    MEL.connect_material_property(orm, "R", MP.MP_AMBIENT_OCCLUSION)
    MEL.connect_material_property(scalar(m, "Metallic", 0.0, -500, 0), "", MP.MP_METALLIC)
    nrm = expr(m, unreal.MaterialExpressionTextureSampleParameter2D, -900, 480, parameter_name="NormalTex",
               texture=tex["normal"], sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
    MEL.connect_material_property(nrm, "RGB", MP.MP_NORMAL)
    MEL.recompile_material(m)
    return m


def build_emissive_master():
    m = new_material("M_OmegaEmissive")
    MP = unreal.MaterialProperty
    black = expr(m, unreal.MaterialExpressionConstant3Vector, -500, -200, constant=unreal.LinearColor(0, 0, 0, 1))
    MEL.connect_material_property(black, "", MP.MP_BASE_COLOR)
    glow = multiply(m, vector(m, "Color", (1.0, 0.7, 0.35), -900, 0), "", scalar(m, "Intensity", 5.0, -900, 200), "",
                    -500, 50)
    MEL.connect_material_property(glow, "", MP.MP_EMISSIVE_COLOR)
    MEL.connect_material_property(expr(m, unreal.MaterialExpressionConstant, -500, 250, r=0.4), "", MP.MP_ROUGHNESS)
    MEL.recompile_material(m)
    return m


def build_glass_master():
    m = new_material("M_OmegaGlass")
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    m.set_editor_property("two_sided", True)
    try:
        m.set_editor_property("translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_SURFACE)
    except Exception:
        pass
    MP = unreal.MaterialProperty
    MEL.connect_material_property(vector(m, "Tint", (0.45, 0.68, 1.0), -700, -300), "", MP.MP_BASE_COLOR)
    MEL.connect_material_property(scalar(m, "Opacity", GLASS_OPACITY, -700, -100), "", MP.MP_OPACITY)
    MEL.connect_material_property(expr(m, unreal.MaterialExpressionConstant, -700, 0, r=0.03), "", MP.MP_ROUGHNESS)
    MEL.connect_material_property(expr(m, unreal.MaterialExpressionConstant, -700, 80, r=0.9), "", MP.MP_SPECULAR)
    glow = multiply(m, vector(m, "EmissiveColor", (0.1, 0.36, 1.0), -900, 200), "",
                    scalar(m, "EmissiveIntensity", 0.5, -900, 400), "", -500, 250)
    MEL.connect_material_property(glow, "", MP.MP_EMISSIVE_COLOR)
    MEL.recompile_material(m)
    return m


def build_instances(manifest, tex):
    masters = dict(pbr=build_hull_master(tex), emit=build_emissive_master(), glass=build_glass_master())
    blender_sun = manifest.get("light_energy", {}).get("sun", 5.0)
    # keep Blender's emitter / lit-surface ratio: Unreal nits = strength * lux / (pi * Blender sun irradiance)
    emissive_scale = SUN_LUX / (math.pi * blender_sun) * EMISSIVE_BOOST
    folder = f"{DEST}/Materials/Instances"
    out = {}
    for name, spec in manifest["materials"].items():
        mi = get_or_create(f"MI_{name}", folder, unreal.MaterialInstanceConstant,
                           unreal.MaterialInstanceConstantFactoryNew())
        kind = spec["kind"]
        MEL.set_material_instance_parent(mi, masters[kind])
        if kind == "pbr":
            MEL.set_material_instance_vector_parameter_value(mi, "Tint", unreal.LinearColor(*spec["color"], 1.0))
            MEL.set_material_instance_scalar_parameter_value(mi, "Metallic", float(spec.get("metal", 0.0)))
        elif kind == "emit":
            MEL.set_material_instance_vector_parameter_value(mi, "Color", unreal.LinearColor(*spec["color"], 1.0))
            MEL.set_material_instance_scalar_parameter_value(mi, "Intensity", spec["strength"] * emissive_scale)
        else:
            MEL.set_material_instance_vector_parameter_value(mi, "Tint", unreal.LinearColor(*spec["color"], 1.0))
            MEL.set_material_instance_vector_parameter_value(mi, "EmissiveColor",
                                                             unreal.LinearColor(*spec["emit"], 1.0))
            MEL.set_material_instance_scalar_parameter_value(mi, "EmissiveIntensity",
                                                             spec["strength"] * emissive_scale * 4.0)
        MEL.update_material_instance(mi)
        EAL.save_loaded_asset(mi)
        out[name] = mi
    log(f"{len(out)} material instances")
    return out


def assign_materials(mesh, instances):
    lookup = {k.lower(): v for k, v in instances.items()}
    missing = []
    for i, sm in enumerate(mesh.get_editor_property("static_materials")):
        slot = str(sm.get_editor_property("material_slot_name"))
        key = re.sub(r"([._]\d+|_mat|_material)$", "", slot, flags=re.IGNORECASE).lower()
        mi = lookup.get(slot.lower()) or lookup.get(key)
        if mi is None:
            missing.append(slot)
            continue
        mesh.set_material(i, mi)
    EAL.save_loaded_asset(mesh)
    if missing:
        unreal.log_warning(f"[omega] no material for slots {missing} on {mesh.get_name()}")


# ----------------------------------------------------------------------------- scene

def stage_scene(manifest, hull, glass):
    actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    for a in actors.get_all_level_actors():
        if a.get_actor_label().startswith("Omega_"):
            actors.destroy_actor(a)
    zero = unreal.Vector(0, 0, 0)
    rot0 = unreal.Rotator(0, 0, 0)

    def spawn(cls_or_asset, label, loc=zero, rot=rot0):
        if isinstance(cls_or_asset, type):                 # an actor class
            a = actors.spawn_actor_from_class(cls_or_asset, loc, rot)
        else:                                               # an asset, e.g. a static mesh
            a = actors.spawn_actor_from_object(cls_or_asset, loc, rot)
        a.set_actor_label(label)
        a.set_folder_path("OmegaShip")
        return a

    spawn(hull, "Omega_Hull")
    spawn(glass, "Omega_ReactorGlass")

    energy = manifest.get("light_energy", {})
    lux_per_unit = SUN_LUX / energy.get("sun", 5.0)
    sun = spawn(unreal.DirectionalLight, "Omega_Sun", rot=unreal.MathLibrary.make_rot_from_x(
        ue_dir(manifest["sun_direction"])))
    lc = sun.get_component_by_class(unreal.DirectionalLightComponent)
    lc.set_editor_property("intensity", SUN_LUX)
    lc.set_editor_property("light_color", color8(manifest.get("sun_color", (1.0, 0.91, 0.79))))
    lc.set_editor_property("atmosphere_sun_light", False)

    # shadowless fill / planet bounce, at the same ratio to the key light as in Blender
    for fill in manifest.get("fill_lights", []):
        fa = spawn(unreal.DirectionalLight, f"Omega_{fill['name']}",
                   rot=unreal.MathLibrary.make_rot_from_x(ue_dir(fill["direction"])))
        fc = fa.get_component_by_class(unreal.DirectionalLightComponent)
        fc.set_editor_property("intensity", fill["energy"] * lux_per_unit)
        fc.set_editor_property("light_color", color8(fill["color"]))
        fc.set_editor_property("cast_shadows", False)
        fc.set_editor_property("atmosphere_sun_light", False)

    # the planet gets its own sun on a lighting channel no mesh uses (Blender used light linking for this)
    psun = spawn(unreal.DirectionalLight, "Omega_PlanetSun", rot=unreal.MathLibrary.make_rot_from_x(
        ue_dir(manifest.get("planet_sun_direction", manifest["sun_direction"]))))
    pc = psun.get_component_by_class(unreal.DirectionalLightComponent)
    # Blender shades its planet with its own emissive materials, so this is set by eye rather than converted
    pc.set_editor_property("intensity", PLANET_SUN_LUX)
    pc.set_editor_property("atmosphere_sun_light", True)
    pc.set_editor_property("atmosphere_sun_light_index", 0)
    pc.set_editor_property("cast_shadows", False)
    pc.set_editor_property("lighting_channels", unreal.LightingChannels(channel0=False, channel1=False,
                                                                          channel2=True))

    # thin-atmosphere planet whose horizon matches the concept frame (camera ~8 km above the surface)
    planet = manifest["planet"]
    sky = spawn(unreal.SkyAtmosphere, "Omega_Planet", loc=ue_point(planet["center"]))
    sc = sky.get_component_by_class(unreal.SkyAtmosphereComponent)
    sc.set_editor_property("transform_mode", unreal.SkyAtmosphereTransformMode.PLANET_CENTER_AT_COMPONENT_TRANSFORM)
    sc.set_editor_property("bottom_radius", planet["radius"] / 1000.0)            # km
    sc.set_editor_property("atmosphere_height", 5.0)                              # km, below the camera
    sc.set_editor_property("rayleigh_exponential_distribution", 1.2)
    sc.set_editor_property("mie_exponential_distribution", 0.4)
    sc.set_editor_property("rayleigh_scattering_scale", 0.12)
    sc.set_editor_property("ground_albedo", color8((0.01, 0.03, 0.08)))

    ppv = spawn(unreal.PostProcessVolume, "Omega_PostProcess")
    ppv.set_editor_property("unbound", True)
    s = ppv.get_editor_property("settings")
    for key, value in (("override_auto_exposure_min_brightness", True), ("auto_exposure_min_brightness", EXPOSURE_EV100),
                       ("override_auto_exposure_max_brightness", True), ("auto_exposure_max_brightness", EXPOSURE_EV100),
                       ("override_auto_exposure_bias", True), ("auto_exposure_bias", 0.0),
                       ("override_bloom_intensity", True), ("bloom_intensity", 1.0),
                       ("override_vignette_intensity", True), ("vignette_intensity", 0.3)):
        try:
            s.set_editor_property(key, value)
        except Exception as exc:
            unreal.log_warning(f"[omega] post-process setting {key} skipped: {exc}")
    ppv.set_editor_property("settings", s)

    camd = manifest["camera"]
    cam_rot = unreal.MathLibrary.make_rot_from_xz(ue_dir(camd["forward"]), ue_dir(camd["up"]))
    cam = spawn(unreal.CineCameraActor, "Omega_ShotCamera", loc=ue_point(camd["location"]), rot=cam_rot)
    cc = cam.get_cine_camera_component()
    fb = cc.get_editor_property("filmback")
    fb.set_editor_property("sensor_width", camd["sensor_width_mm"])
    fb.set_editor_property("sensor_height", camd["sensor_width_mm"] / camd.get("aspect", 16.0 / 9.0))
    cc.set_editor_property("filmback", fb)
    cc.set_editor_property("current_focal_length", camd["focal_length_mm"])
    fs = cc.get_editor_property("focus_settings")
    fs.set_editor_property("focus_method", unreal.CameraFocusMethod.DISABLE)
    cc.set_editor_property("focus_settings", fs)
    log("scene staged: pilot 'Omega_ShotCamera' to see the concept framing")


# ----------------------------------------------------------------------------- main

def main():
    manifest_path = os.path.join(EXPORT_DIR, "omega_manifest.json")
    if not os.path.isfile(manifest_path):
        raise RuntimeError(f"{manifest_path} not found - run build_omega_ship.py --export first, "
                           "or set OMEGA_EXPORT_DIR")
    with open(manifest_path, "r", encoding="utf-8") as fh:
        manifest = json.load(fh)
    for sub in ("Textures", "Meshes", "Materials", "Materials/Instances"):
        EAL.make_directory(f"{DEST}/{sub}")
    tex = import_textures()
    hull = import_mesh("SM_OmegaShip_Hull", nanite=True)
    glass = import_mesh("SM_OmegaShip_Glass", nanite=False)     # translucent: Nanite does not apply
    instances = build_instances(manifest, tex)
    assign_materials(hull, instances)
    assign_materials(glass, instances)
    EAL.save_directory(DEST)
    if SPAWN_SCENE:
        stage_scene(manifest, hull, glass)
    log("done")


if __name__ == "__main__":
    main()
