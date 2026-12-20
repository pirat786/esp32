// Parametric 22 mm watch strap cradle for Waveshare ESP32-S3-Touch-AMOLED-1.43C
// Packaged circular case: Ø50.20 x 14.50 mm (bezel Ø48.00 mm, screen Ø36.55 mm)
// Print flat on bed (Z=0), NO supports needed (PLA / PETG, 0.2 mm layer, 3-4 walls)

$fn = 96;

// --- Case & fit parameters (mm) ---
case_d       = 50.2;   // Measured outer diameter of your watch case
clearance    = 0.4;    // FDM fit clearance (increase to 0.6 if too tight)
d_in         = case_d + clearance;
wall         = 2.2;
d_out        = d_in + 2 * wall;

t_bot        = 2.0;    // Bottom floor thickness
h_case       = 14.5;   // Cavity height for watch case
t_lip        = 1.0;    // Top snap-fit retaining lip thickness
d_lip_in     = 47.6;   // Opening diameter of top lip (>36.55 screen, <50.2 case)
d_bot_hole   = 30.0;   // Thumb push-out / speaker hole in bottom
bot_chamfer  = 1.0;    // Outer bottom comfort chamfer

// --- Open-side dual-claw cutouts (106° open arc per side) ---
// Solid ±37° claws at 12 and 6 o'clock keep the Ø50.2 watch trapped (gap 40.4 mm),
// while exposing BOTH right-side buttons + USB-C + mics and left-side speaker grill.
claw_half_deg = 37.0;
side_cut_half = 90.0 - claw_half_deg;  // 53° -> 106° opening each side
side_cut_z0   = t_bot + 0.8;           // 2.8 mm low rim lip

// --- 22 mm watch strap lugs (+Y and -Y) ---
strap_w      = 22.4;   // Inner gap between lug horns (fits 22 mm strap)
horn_w       = 4.2;    // Thickness of each horn
lug_y_start  = 24.0;   // Embeds inside circular wall
lug_y_tip    = 35.5;   // Tip distance from center
lug_z_base   = 11.5;   // Height near watch body
lug_z_tip    = 9.5;    // Height near tip
lug_tip_r    = 4.0;    // Tip rounding radius
pin_y        = 31.8;   // Spring-bar hole center distance from center
pin_z        = 5.0;    // Spring-bar height from bed
pin_d        = 1.8;    // Spring-bar hole diameter (1.5-1.8 mm quick-release)

module cradle_body() {
    r_out = d_out / 2;
    r_in  = d_in / 2;
    r_lip = d_lip_in / 2;
    r_bot = d_bot_hole / 2;
    z_cav = t_bot + h_case;
    z_top = z_cav + t_lip;

    rotate_extrude()
        polygon([
            [r_bot, 0],
            [r_out - bot_chamfer, 0],
            [r_out, bot_chamfer],
            [r_out, z_top - 0.35],
            [r_out - 0.35, z_top],
            [r_lip + 0.6, z_top],
            [r_lip, z_top - 0.6],
            [r_lip, z_cav],
            [r_in, z_cav],
            [r_in, t_bot],
            [r_bot, t_bot]
        ]);
}

module lug_horn(x_center, y_sign) {
    tip_r  = min(lug_tip_r, lug_z_tip / 2);
    tip_cy = lug_y_tip - tip_r;
    tip_cz = lug_z_tip - tip_r;

    translate([x_center, 0, 0])
    scale([1, y_sign, 1])
    intersection() {
        hull() {
            translate([-horn_w/2, lug_y_start, 0])
                cube([horn_w, 2.0, lug_z_base]);
            translate([0, tip_cy, tip_cz])
                rotate([0, 90, 0])
                    cylinder(h = horn_w, r = tip_r, center = true);
            translate([-horn_w/2, tip_cy - tip_r * 0.4, 0])
                cube([horn_w, tip_r * 1.4, min(tip_r, 2.2)]);
            translate([-horn_w/2, lug_y_tip - 0.8, 0])
                cube([horn_w, 0.8, 1.4]);
        }
        translate([-horn_w, lug_y_start - 2, 0])
            cube([horn_w * 2, 40, 30]);
    }
}

module sector_cut(center_deg, half_deg, r, z0, z1) {
    steps = 36;
    pts = concat([[0, 0]], [
        for (i = [0 : steps])
            let (a = center_deg - half_deg + (2 * half_deg * i) / steps)
            [r * cos(a), r * sin(a)]
    ]);
    translate([0, 0, z0])
        linear_extrude(height = z1 - z0)
            polygon(pts);
}

difference() {
    union() {
        cradle_body();
        x_h = strap_w/2 + horn_w/2;
        lug_horn(+x_h, +1);
        lug_horn(-x_h, +1);
        lug_horn(+x_h, -1);
        lug_horn(-x_h, -1);
    }

    // Clear inner cavity from lug roots
    translate([0, 0, t_bot])
        cylinder(h = h_case, d = d_in);

    // Wide 106° open-side cutouts (+X: 2 buttons + USB-C + mics; -X: speaker + mic)
    sector_cut(0,   side_cut_half, d_out, side_cut_z0, t_bot + h_case + t_lip + 4);
    sector_cut(180, side_cut_half, d_out, side_cut_z0, t_bot + h_case + t_lip + 4);

    // Spring-bar through-holes
    for (ys = [-1, 1])
        translate([0, ys * pin_y, pin_z])
            rotate([0, 90, 0])
                cylinder(h = strap_w + 2 * horn_w + 8, d = pin_d, center = true);
}
