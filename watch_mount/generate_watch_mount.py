"""Parametric snap-fit 22 mm watch strap mount generator for
Waveshare ESP32-S3-Touch-AMOLED-1.43C (packaged Ø50.20 x 14.50 mm case).

Outputs:
  - waveshare_143c_watch_mount_22mm.stl  (binary STL, watertight manifold)
  - preview.png                          (Top, Side, Front, Isometric views)
"""

from __future__ import annotations

import math
import struct
from pathlib import Path

import manifold3d as m3d
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from mpl_toolkits.mplot3d.art3d import Poly3DCollection
import numpy as np

# ---------------------------------------------------------------------------
# Parametric mechanical dimensions (mm)
# ---------------------------------------------------------------------------
CASE_D = 50.2          # Waveshare 1.43C outer case diameter
CLEARANCE = 0.4        # FDM radial/diametral fit clearance (PLA/PETG)
D_IN = CASE_D + CLEARANCE  # 50.6 mm inner cavity diameter
WALL = 2.2
D_OUT = D_IN + 2.0 * WALL  # 55.0 mm outer diameter

T_BOT = 2.0            # Flat bottom floor (support-free printing)
H_CASE = 14.5          # Case thickness / cavity height
T_LIP = 1.0            # Top retaining snap lip thickness
D_LIP_IN = 47.6        # Retaining lip opening (> Ø36.55 screen, < Ø50.2 case)
D_BOT_HOLE = 30.0      # Bottom thumb-release / speaker-vent opening
BOT_CHAMFER = 1.0      # 45° outer bottom comfort chamfer

# Open-side dual-claw cutouts (leaves ±37° solid claws at 12 and 6 o'clock,
# opening 106° arcs on both +X and -X rims for 2 buttons, USB-C, mics & speaker)
CLAW_HALF_ANGLE_DEG = 37.0
SIDE_CUT_HALF_DEG = 90.0 - CLAW_HALF_ANGLE_DEG  # 53° -> 106° total opening per side
SIDE_CUT_Z0 = T_BOT + 0.8                       # 2.8 mm from bed (0.8 mm rim lip)

# 22 mm watch strap lugs (+Y and -Y)
STRAP_W = 22.4         # Gap between horns (fits 22 mm strap + 0.4 mm)
HORN_W = 4.2           # Thickness of each lug horn along X
LUG_Y_START = 24.0     # Merged solidly inside outer cylinder wall
LUG_Y_TIP = 35.5       # Outer tip distance from center
LUG_Z_BASE_TOP = 11.5  # Lug height near the body
LUG_Z_TIP_TOP = 9.5    # Tapered height near tip
LUG_TIP_R = 4.0        # Rounding radius at lug tip
PIN_Y = 31.8           # Spring bar center distance from center (4.3 mm from wall)
PIN_Z = 5.0            # Spring bar height from bottom
PIN_D = 1.8            # Spring bar hole diameter (standard 1.5–1.8 mm)

CIRC_SEG = 96

OUT_DIR = Path(__file__).resolve().parent
STL_PATH = OUT_DIR / "waveshare_143c_watch_mount_22mm.stl"
PREVIEW_PATH = OUT_DIR / "preview.png"


def make_body() -> m3d.Manifold:
    """Revolved main cradle body with chamfered bottom, cavity, and snap lip."""
    r_out = D_OUT / 2.0
    r_in = D_IN / 2.0
    r_lip = D_LIP_IN / 2.0
    r_bot = D_BOT_HOLE / 2.0
    z_cav_top = T_BOT + H_CASE
    z_top = z_cav_top + T_LIP

    # 2D profile in (radius, z) revolved around Z axis
    profile = [
        (r_bot, 0.0),
        (r_out - BOT_CHAMFER, 0.0),
        (r_out, BOT_CHAMFER),
        (r_out, z_top - 0.35),
        (r_out - 0.35, z_top),
        (r_lip + 0.6, z_top),      # 45° lead-in bevel at top snap opening
        (r_lip, z_top - 0.6),
        (r_lip, z_cav_top),
        (r_in, z_cav_top),
        (r_in, T_BOT),
        (r_bot, T_BOT),
    ]
    cs = m3d.CrossSection([profile])
    return m3d.Manifold.revolve(cs, CIRC_SEG)


def make_lug_horn(x_center: float, y_sign: float) -> m3d.Manifold:
    """Create a single tapered, rounded-tip watch lug horn along +Y or -Y."""
    # 2D profile in (y_abs, z) extruded along X
    # Build rounded tip end with hull of root box + tip cylinder along X
    root_len = 2.0
    root = m3d.Manifold.cube([HORN_W, root_len, LUG_Z_BASE_TOP], center=False).translate(
        [-HORN_W / 2.0, LUG_Y_START, 0.0]
    )

    tip_r = min(LUG_TIP_R, LUG_Z_TIP_TOP / 2.0)
    tip_cy = LUG_Y_TIP - tip_r
    tip_cz_top = LUG_Z_TIP_TOP - tip_r
    tip_cz_bot = min(tip_r, 2.2)

    cyl_top = m3d.Manifold.cylinder(
        HORN_W, tip_r, tip_r, 48, True
    ).rotate([0.0, 90.0, 0.0]).translate([0.0, tip_cy, tip_cz_top])

    # Keep flat bottom on bed (z = 0) for support-free printing
    tip_base = m3d.Manifold.cube(
        [HORN_W, tip_r * 1.4, tip_cz_bot], center=False
    ).translate([-HORN_W / 2.0, tip_cy - tip_r * 0.4, 0.0])

    # Rounded front bottom corner at tip (radius 1.4 mm on z=0)
    front_pad = m3d.Manifold.cube(
        [HORN_W, 0.8, 1.4], center=False
    ).translate([-HORN_W / 2.0, LUG_Y_TIP - 0.8, 0.0])

    horn = m3d.Manifold.hull(root + cyl_top + tip_base + front_pad)

    # Ensure strictly flat z >= 0 (clip any microscopic rounding below 0)
    clip_box = m3d.Manifold.cube([HORN_W + 4.0, 40.0, 30.0], center=False).translate(
        [-(HORN_W + 4.0) / 2.0, LUG_Y_START - 2.0, 0.0]
    )
    horn = horn ^ clip_box

    if y_sign < 0.0:
        horn = horn.mirror([0.0, 1.0, 0.0])

    return horn.translate([x_center, 0.0, 0.0])


def make_sector_cut(center_deg: float, half_deg: float, r: float, z0: float, z1: float) -> m3d.Manifold:
    """Create a pie-sector prism cutout centered at polar angle center_deg (0=+X, 90=+Y)."""
    steps = 36
    pts = [(0.0, 0.0)]
    for i in range(steps + 1):
        a = math.radians(center_deg - half_deg + (2.0 * half_deg * i) / steps)
        pts.append((r * math.cos(a), r * math.sin(a)))
    cs = m3d.CrossSection([pts])
    return m3d.Manifold.extrude(cs, z1 - z0).translate([0.0, 0.0, z0])


def build_mount() -> m3d.Manifold:
    body = make_body()
    x_horn = STRAP_W / 2.0 + HORN_W / 2.0

    lugs = [
        make_lug_horn(+x_horn, +1.0),
        make_lug_horn(-x_horn, +1.0),
        make_lug_horn(+x_horn, -1.0),
        make_lug_horn(-x_horn, -1.0),
    ]
    mount = body
    for lug in lugs:
        mount = mount + lug

    # Wide 106° open-side cutouts:
    #   +X right side: 2 oval buttons (PWR + BOOT), mics, USB-C port
    #   -X left side: side speaker grill & mic pinhole
    z_cut_top = T_BOT + H_CASE + T_LIP + 4.0
    cut_r = D_OUT
    right_cut = make_sector_cut(0.0, SIDE_CUT_HALF_DEG, cut_r, SIDE_CUT_Z0, z_cut_top)
    left_cut = make_sector_cut(180.0, SIDE_CUT_HALF_DEG, cut_r, SIDE_CUT_Z0, z_cut_top)

    # Spring-bar pin holes along X
    pin_span = STRAP_W + 2.0 * HORN_W + 8.0
    pin_pos = m3d.Manifold.cylinder(
        pin_span, PIN_D / 2.0, PIN_D / 2.0, 32, True
    ).rotate([0.0, 90.0, 0.0]).translate([0.0, PIN_Y, PIN_Z])

    pin_neg = m3d.Manifold.cylinder(
        pin_span, PIN_D / 2.0, PIN_D / 2.0, 32, True
    ).rotate([0.0, 90.0, 0.0]).translate([0.0, -PIN_Y, PIN_Z])

    # Clean out cavity interior so lug roots never intrude inside D_IN
    inner_clear = m3d.Manifold.cylinder(
        H_CASE, D_IN / 2.0, D_IN / 2.0, CIRC_SEG, False
    ).translate([0.0, 0.0, T_BOT])

    mount = mount - inner_clear - right_cut - left_cut - pin_pos - pin_neg
    return mount


def export_binary_stl(mesh: m3d.Mesh, path: Path) -> tuple[int, int]:
    verts = np.asarray(mesh.vert_properties[:, :3], dtype=np.float32)
    tris = np.asarray(mesh.tri_verts, dtype=np.int32)
    v0 = verts[tris[:, 0]]
    v1 = verts[tris[:, 1]]
    v2 = verts[tris[:, 2]]
    normals = np.cross(v1 - v0, v2 - v0)
    lengths = np.linalg.norm(normals, axis=1, keepdims=True)
    lengths = np.where(lengths == 0.0, 1.0, lengths)
    normals = (normals / lengths).astype(np.float32)

    header = b"Waveshare ESP32-S3-Touch-AMOLED-1.43C 22mm Mount".ljust(80, b"\x00")
    with open(path, "wb") as f:
        f.write(header)
        f.write(struct.pack("<I", len(tris)))
        for i in range(len(tris)):
            n = normals[i]
            a, b, c = v0[i], v1[i], v2[i]
            f.write(
                struct.pack(
                    "<12fH",
                    n[0], n[1], n[2],
                    a[0], a[1], a[2],
                    b[0], b[1], b[2],
                    c[0], c[1], c[2],
                    0,
                )
            )
    return len(verts), len(tris)


def render_preview(mesh: m3d.Mesh, bbox: tuple[float, ...], path: Path) -> None:
    verts = np.asarray(mesh.vert_properties[:, :3], dtype=np.float32)
    tris = np.asarray(mesh.tri_verts, dtype=np.int32)
    v0, v1, v2 = verts[tris[:, 0]], verts[tris[:, 1]], verts[tris[:, 2]]
    normals = np.cross(v1 - v0, v2 - v0)
    nl = np.linalg.norm(normals, axis=1, keepdims=True)
    normals = normals / np.where(nl == 0.0, 1.0, nl)

    fig = plt.figure(figsize=(12, 9), facecolor="#10151f")
    fig.suptitle(
        "Waveshare ESP32-S3-Touch-AMOLED-1.43C — 22 mm Strap Mount (PLA/PETG)",
        color="#e6f0ff",
        fontsize=14,
        fontweight="bold",
        y=0.97,
    )

    views = [
        (221, "Top View (XY)", 90, -90),
        (222, "Isometric View", 32, -48),
        (223, "Right: 2 Buttons + USB-C (+X)", 8, 0),
        (224, "Left: Speaker + Mic (-X)", 8, 180),
    ]

    light = np.array([0.45, -0.55, 0.70], dtype=np.float32)
    light /= np.linalg.norm(light)
    shade = np.clip(0.28 + 0.65 * np.maximum(0.0, normals @ light), 0.18, 1.0)
    base_rgb = np.array([0.16, 0.76, 0.92], dtype=np.float32)
    face_colors = np.clip(shade[:, None] * base_rgb[None, :], 0.0, 1.0)
    rgba = np.concatenate([face_colors, np.ones((len(tris), 1), dtype=np.float32)], axis=1)

    poly_verts = verts[tris]
    span = max(bbox[3] - bbox[0], bbox[4] - bbox[1], bbox[5] - bbox[2]) * 0.56
    cx = (bbox[0] + bbox[3]) * 0.5
    cy = (bbox[1] + bbox[4]) * 0.5
    cz = (bbox[2] + bbox[5]) * 0.5

    for sub, title, elev, azim in views:
        ax = fig.add_subplot(sub, projection="3d", facecolor="#10151f")
        coll = Poly3DCollection(poly_verts, facecolors=rgba, edgecolor="none", antialiased=False)
        ax.add_collection3d(coll)
        ax.set_xlim(cx - span, cx + span)
        ax.set_ylim(cy - span, cy + span)
        ax.set_zlim(cz - span * 0.65, cz + span * 0.65)
        ax.set_box_aspect((1.0, 1.0, 0.65))
        ax.view_init(elev=elev, azim=azim)
        ax.set_title(title, color="#b8cde6", fontsize=11, pad=6)
        ax.set_axis_off()

    info = (
        f"Outer Ø{D_OUT:.1f}  |  Cavity Ø{D_IN:.1f}  |  H {T_BOT + H_CASE + T_LIP:.1f}  |  "
        f"Lug-to-Lug {2.0 * LUG_Y_TIP:.1f}  |  Open sides: 2×{2.0 * SIDE_CUT_HALF_DEG:.0f}° "
        f"(2 buttons + USB-C + speaker free)"
    )
    fig.text(0.5, 0.025, info, ha="center", color="#9ad6ea", fontsize=10)
    plt.tight_layout(rect=[0.0, 0.045, 1.0, 0.94])
    fig.savefig(path, dpi=140, facecolor="#10151f")
    plt.close(fig)


def main() -> None:
    mount = build_mount()
    status = mount.status()
    mesh = mount.to_mesh()
    bbox = mount.bounding_box()
    vol_cm3 = mount.volume() / 1000.0
    n_verts, n_tris = export_binary_stl(mesh, STL_PATH)
    render_preview(mesh, bbox, PREVIEW_PATH)

    print(f"STATUS={status}")
    print(f"VERTS={n_verts} TRIS={n_tris}")
    print(f"VOLUME_CM3={vol_cm3:.2f}")
    print(
        f"BBOX_MM=({bbox[3]-bbox[0]:.2f} x {bbox[4]-bbox[1]:.2f} x {bbox[5]-bbox[2]:.2f}) "
        f"Z=[{bbox[2]:.2f}, {bbox[5]:.2f}]"
    )
    print(f"STL={STL_PATH} ({STL_PATH.stat().st_size} bytes)")
    print(f"PREVIEW={PREVIEW_PATH} ({PREVIEW_PATH.stat().st_size} bytes)")
    assert status == m3d.Error.NoError, f"Mesh not manifold: {status}"


if __name__ == "__main__":
    main()
