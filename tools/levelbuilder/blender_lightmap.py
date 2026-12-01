"""Corre dentro de Blender: hornea el lightmap de la base fija de una escena con Cycles (en la GPU si la hay).

    blender --background --python blender_lightmap.py -- --plan <lightmap_plan.json> --out <atlas.png>

Cada modelo que recibe (piso, edificios) trae un segundo juego de UV ('Lightmap', hecho por blender_batch.py) en [0, 1];
aquí cada copia lo mueve a su rectángulo del atlas. Los que solo tapan (árboles, postes) se ponen tal cual. Un plano
grande abajo hace de suelo fuera de la escena.

Tres horneadas:
  - el cielo (directa y rebotes), sin el sol;
  - el rebote del sol (solo indirecta), sin el cielo;
  - la sombra del sol.
Each bake then goes through OpenImageDenoise (Blender's compositor): Cycles' bakes are never denoised, and 256 samples
left grain in the corners and the shade. The baked normal guides it, so a wall's edge and a chart's border stay sharp.
The plan's "denoise": false turns it off (to compare).
El atlas sale en PNG: RGB = raíz de ((cielo + rebote del sol) * normalización * 0.5): el juego lo eleva al cuadrado y lo
duplica (la raíz deja más niveles a lo oscuro, donde el ojo los nota); A = 1 al sol, 0 a la sombra. La normalización deja el piso abierto típico en el ambiente del nivel.

El plan (lightmaps.py lo escribe): {"atlas": N, "samples": N, "sun": {"travel": [x, y, z], "color": [r, g, b]},
"sky": {"top": [...], "horizon": [...]}, "ambient": [r, g, b], "bounds": [x0, y0, x1, y1],
"receivers": [{"path", "x", "y", "z", "yaw", "scale", "uv": [escala, u0, v0], "reference": bool}],
"occluders": [{"path", "x", "y", "z", "yaw", "scale"}]}. Ejes del nivel (x este, y norte, z arriba).
"""
import argparse
import json
import math
import os
import sys
import tempfile
import time

import bpy
import numpy as np
from mathutils import Vector


def args_after_dashes():
    parser = argparse.ArgumentParser()
    parser.add_argument('--plan', required=True)
    parser.add_argument('--out', required=True)
    return parser.parse_args(sys.argv[sys.argv.index('--') + 1:])


def use_gpu(scene):
    scene.render.engine = 'CYCLES'
    prefs = bpy.context.preferences.addons['cycles'].preferences
    for kind in ('OPTIX', 'CUDA', 'HIP', 'ONEAPI', 'METAL'):
        try:
            prefs.compute_device_type = kind
        except TypeError:
            continue
        prefs.get_devices()
        devices = [d for d in prefs.devices if d.type == kind]
        if devices:
            for d in prefs.devices:
                d.use = d.type == kind
            scene.cycles.device = 'GPU'
            print('LIGHTMAP device', kind, ', '.join(d.name for d in devices))
            return
    scene.cycles.device = 'CPU'
    print('LIGHTMAP device CPU')


def import_model(path):
    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=path)
    new = [o for o in bpy.data.objects if o not in before]
    for obj in new:
        for collection in list(obj.users_collection):
            collection.objects.unlink(obj)
    return new


def place(molds, entity, collection, own_mesh):
    """Copias de las mallas del modelo, en el mundo y sin padres. own_mesh: cada copia con su malla (se le mueven las UV)."""
    holder = (Vector((entity['x'], entity['y'], entity['z'])), math.radians(entity['yaw']), entity['scale'])
    import mathutils
    placement = (mathutils.Matrix.Translation(holder[0]) @ mathutils.Matrix.Rotation(holder[1], 4, 'Z')
                 @ mathutils.Matrix.Scale(holder[2], 4))
    out = []
    for obj in molds:
        if obj.type != 'MESH':
            continue
        duplicate = obj.copy()
        duplicate.parent = None
        if own_mesh:
            duplicate.data = obj.data.copy()
        duplicate.matrix_world = placement @ obj.matrix_world
        collection.objects.link(duplicate)
        out.append(duplicate)
    return out


def world_sky(scene, top, horizon, strength):
    world = bpy.data.worlds.new('sky')
    scene.world = world
    world.use_nodes = True
    nodes, links = world.node_tree.nodes, world.node_tree.links
    nodes.clear()
    coords = nodes.new('ShaderNodeTexCoord')
    split = nodes.new('ShaderNodeSeparateXYZ')
    clamp = nodes.new('ShaderNodeClamp')
    mix = nodes.new('ShaderNodeMix')
    mix.data_type = 'RGBA'
    background = nodes.new('ShaderNodeBackground')
    output = nodes.new('ShaderNodeOutputWorld')
    links.new(coords.outputs['Generated'], split.inputs[0])
    links.new(split.outputs['Z'], clamp.inputs['Value'])
    links.new(clamp.outputs[0], mix.inputs['Factor'])
    mix.inputs['A'].default_value = (*horizon, 1.0)
    mix.inputs['B'].default_value = (*top, 1.0)
    links.new(mix.outputs['Result'], background.inputs['Color'])
    links.new(background.outputs[0], output.inputs['Surface'])
    background.inputs['Strength'].default_value = strength
    return background


def drop_faces(obj, materials):
    """The faces of the named materials (water: its second UV is its own, not a place in the atlas) out of the bake."""
    import bmesh
    import re
    slots = {i for i, slot in enumerate(obj.material_slots)
             if slot.material and re.sub(r'\.\d{3}$', '', slot.material.name) in materials}
    if not slots:
        return
    mesh = bmesh.new()
    mesh.from_mesh(obj.data)
    bmesh.ops.delete(mesh, geom=[f for f in mesh.faces if f.material_index in slots], context='FACES')
    mesh.to_mesh(obj.data)
    mesh.free()


def denoise(rgb, normal, size, hdr):
    """One baked layer (size x size x 3, linear) through OpenImageDenoise in a scene of its own: the compositor's Denoise
    node reads it with the baked normal (in -1..1) and a flat albedo (the atlas holds light, not color), renders it at the
    atlas's size and the result is read back from a 32-bit EXR, with no view transform on the way."""
    scene = bpy.data.scenes.new('denoise')
    camera = bpy.data.objects.new('denoise_camera', bpy.data.cameras.new('denoise_camera'))
    scene.collection.objects.link(camera)
    scene.camera = camera
    scene.render.engine = 'BLENDER_WORKBENCH'
    scene.render.resolution_x = scene.render.resolution_y = size
    scene.render.resolution_percentage = 100
    scene.view_settings.view_transform = 'Standard'
    scene.view_settings.look = 'None'
    scene.view_settings.exposure = 0.0
    scene.view_settings.gamma = 1.0
    scene.render.image_settings.file_format = 'OPEN_EXR'
    scene.render.image_settings.color_depth = '32'

    def image(name, data):
        img = bpy.data.images.new(name, size, size, float_buffer=True, alpha=False)
        img.colorspace_settings.name = 'Non-Color'
        rgba = np.ones((size, size, 4), dtype=np.float32)
        rgba[..., :3] = data
        img.pixels.foreach_set(rgba.reshape(-1))
        return img

    color = image('denoise_color', rgb)
    normals = image('denoise_normal', normal)
    albedo = image('denoise_albedo', np.full((size, size, 3), 0.8, dtype=np.float32))
    tree = bpy.data.node_groups.new('denoise', 'CompositorNodeTree')
    scene.compositing_node_group = tree
    tree.interface.new_socket('Image', in_out='OUTPUT', socket_type='NodeSocketColor')
    node = tree.nodes.new('CompositorNodeDenoise')
    for name, img in (('Image', color), ('Normal', normals), ('Albedo', albedo)):
        source = tree.nodes.new('CompositorNodeImage')
        source.image = img
        tree.links.new(source.outputs['Image'], node.inputs[name])
    node.inputs['HDR'].default_value = hdr
    output = tree.nodes.new('NodeGroupOutput')
    tree.links.new(node.outputs['Image'], output.inputs[0])

    path = os.path.join(tempfile.gettempdir(), f'pakal_denoise_{os.getpid()}.exr')
    bpy.ops.render.render(scene=scene.name)
    bpy.data.images['Render Result'].save_render(path, scene=scene)
    result = bpy.data.images.load(path)
    result.colorspace_settings.name = 'Non-Color'
    pixels = np.empty(size * size * 4, dtype=np.float32)
    result.pixels.foreach_get(pixels)
    out = pixels.reshape(size, size, 4)[..., :3].copy()
    for img in (result, color, normals, albedo):
        bpy.data.images.remove(img)
    bpy.data.node_groups.remove(tree)
    bpy.data.objects.remove(camera)
    bpy.data.scenes.remove(scene)
    os.remove(path)
    return np.maximum(out, 0.0)


def main():
    args = args_after_dashes()
    plan = json.loads(open(args.plan, encoding='utf-8').read())
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    use_gpu(scene)
    scene.cycles.samples = plan.get('samples', 256)
    scene.cycles.max_bounces = 4
    scene.cycles.diffuse_bounces = 3
    scene.cycles.glossy_bounces = 0
    scene.cycles.transmission_bounces = 2
    scene.cycles.transparent_max_bounces = 8
    collection = bpy.data.collections.new('lightmap')
    scene.collection.children.link(collection)

    molds = {}
    def mold(path):
        if path not in molds:
            molds[path] = import_model(path)
        return molds[path]

    size = plan['atlas']
    atlas = bpy.data.images.new('lightmap', size, size, float_buffer=True, alpha=False)
    receivers = []
    uv_name = None
    for entity in plan['receivers']:
        copies = place(mold(entity['path']), entity, collection, own_mesh=True)
        scale, u0, v0 = entity['uv']
        for obj in copies:
            layers = obj.data.uv_layers
            if len(layers) < 2:
                print('LIGHTMAP sin UV de lightmap:', entity['path'])
                continue
            layers[0].name = 'UVMap'
            layer = layers[1]
            layer.name = uv_name = 'Lightmap'   # los mismos nombres en todos: al juntarlas se empatan por nombre
            data = np.empty(len(layer.data) * 2, dtype=np.float32)
            layer.data.foreach_get('uv', data)
            data[0::2] = u0 + data[0::2] * scale
            data[1::2] = v0 + data[1::2] * scale
            layer.data.foreach_set('uv', data)
            drop_faces(obj, set(plan.get('skip_materials', [])))
            receivers.append(obj)
    for entity in plan['occluders']:
        place(mold(entity['path']), entity, collection, own_mesh=False)
    # los que reciben, en una sola malla: Cycles hornea objeto por objeto y prepara la escena cada vez (con cientos de
    # losetas, la GPU casi no trabajaba)
    count = len(receivers)
    bpy.ops.object.select_all(action='DESELECT')
    for obj in receivers:
        obj.select_set(True)
    bpy.context.view_layer.objects.active = receivers[0]
    bpy.ops.object.join()
    receivers = [bpy.context.view_layer.objects.active]
    print(f'LIGHTMAP scene ready: {count} receiving meshes, {len(molds)} models', flush=True)

    # el suelo de afuera: un plano gris grande, un poco abajo del piso de la escena (del más bajo de los que reciben: la
    # arena de la orilla y el mar de una ciudad costera bajan de -0.2, y bajo el plano no les llegaba el cielo: ambiente negro)
    x0, y0, x1, y1 = plan['bounds']
    lowest = min((obj.matrix_world @ Vector(corner)).z for obj in receivers for corner in obj.bound_box)
    bpy.ops.mesh.primitive_plane_add(size=1.0, location=((x0 + x1) / 2, (y0 + y1) / 2, min(-0.2, lowest - 0.3)))
    floor = bpy.context.active_object
    floor.scale = (x1 - x0 + 400.0, y1 - y0 + 400.0, 1.0)
    gray = bpy.data.materials.new('outside')
    gray.use_nodes = True
    gray.node_tree.nodes['Principled BSDF'].inputs['Base Color'].default_value = (0.25, 0.25, 0.23, 1.0)
    floor.data.materials.append(gray)
    for c in list(floor.users_collection):
        c.objects.unlink(floor)
    collection.objects.link(floor)

    # cada material de los que reciben hornea al atlas (el nodo de imagen activo, sin conectar)
    for material in {slot.material for obj in receivers for slot in obj.material_slots if slot.material}:
        material.use_nodes = True
        node = material.node_tree.nodes.new('ShaderNodeTexImage')
        node.image = atlas
        node.select = True
        material.node_tree.nodes.active = node

    # luces: el sol con su dirección y color; el cielo con un brillo tal que un piso abierto recibe el ambiente
    sun_data = bpy.data.lights.new('sun', 'SUN')
    sun_data.angle = math.radians(1.5)
    sun = bpy.data.objects.new('sun', sun_data)
    collection.objects.link(sun)
    travel = Vector(plan['sun']['travel']).normalized()
    sun.rotation_euler = travel.to_track_quat('-Z', 'Y').to_euler()
    color = plan['sun']['color']
    strength = max(color)
    sun_data.color = [c / strength for c in color]
    sky = world_sky(scene, plan['sky']['top'], plan['sky']['horizon'], 1.0)
    sky_mean = (np.mean(plan['sky']['top']) + np.mean(plan['sky']['horizon'])) / 2
    sky_strength = float(np.mean(plan['ambient']) / max(sky_mean, 1e-4) / math.pi)

    bpy.ops.object.select_all(action='DESELECT')
    for obj in receivers:
        obj.select_set(True)
    bpy.context.view_layer.objects.active = receivers[0]

    def bake(kind, passes=None, **extra):
        start = time.time()
        options = dict(type=kind, uv_layer=uv_name, margin=4, margin_type='EXTEND', use_clear=True, target='IMAGE_TEXTURES', **extra)
        if passes:
            options['pass_filter'] = passes
            options['use_selected_to_active'] = False
        bpy.ops.object.bake(**options)
        pixels = np.empty(size * size * 4, dtype=np.float32)
        atlas.pixels.foreach_get(pixels)
        print(f'LIGHTMAP   {kind} {time.time() - start:.0f} s', flush=True)
        return pixels.reshape(size, size, 4)[..., :3].copy()

    sun_data.energy = 0.0
    sky.inputs['Strength'].default_value = sky_strength
    print('LIGHTMAP baking sky...', flush=True)
    sky_light = bake('DIFFUSE', {'DIRECT', 'INDIRECT'})
    sun_data.energy = strength
    sky.inputs['Strength'].default_value = 0.0
    print('LIGHTMAP baking sun bounce...', flush=True)
    bounce = bake('DIFFUSE', {'INDIRECT'})
    print('LIGHTMAP baking sun shadow...', flush=True)
    scene.cycles.samples = max(16, plan.get('samples', 256) // 4)
    shadow = bake('SHADOW')
    if plan.get('denoise', True):
        print('LIGHTMAP baking normals (to guide the denoiser)...', flush=True)
        normal = bake('NORMAL', normal_space='OBJECT') * 2.0 - 1.0
        start = time.time()
        sky_light = denoise(sky_light, normal, size, True)
        bounce = denoise(bounce, normal, size, True)
        shadow = denoise(shadow, normal, size, False)
        print(f'LIGHTMAP   denoised {time.time() - start:.0f} s', flush=True)

    # normalización: la mediana del piso abierto (los rectángulos marcados de referencia) queda en el ambiente del nivel
    indirect = sky_light + bounce
    mask = np.zeros((size, size), dtype=bool)
    for entity in plan['receivers']:
        if entity.get('reference'):
            scale, u0, v0 = entity['uv']
            a, b = int(u0 * size), int(v0 * size)
            n = max(1, int(scale * size))
            mask[b:b + n, a:a + n] = True
    level = indirect[mask].mean(axis=1) if mask.any() else indirect.reshape(-1, 3).mean(axis=1)
    level = level[level > 1e-4]
    typical = float(np.median(level)) if len(level) else 1.0
    # (a relative atlas: the open floor at 1, the game's probes give the light's level and color)
    norm = (1.0 if plan.get('relative') else float(np.mean(plan['ambient']))) / max(typical, 1e-4)
    out = np.empty((size, size, 4), dtype=np.float32)
    out[..., :3] = np.sqrt(np.clip(indirect * norm * 0.5, 0.0, 1.0))
    out[..., 3] = np.clip(shadow.mean(axis=2), 0.0, 1.0)
    result = bpy.data.images.new('result', size, size, alpha=True)
    result.pixels.foreach_set(out.reshape(-1))
    result.filepath_raw = args.out
    result.file_format = 'PNG'
    scene.render.image_settings.color_mode = 'RGBA'
    result.save()
    print('LIGHTMAP normalization', round(norm, 3), 'receivers', len(receivers))
    print('LIGHTMAP_DONE')


main()
