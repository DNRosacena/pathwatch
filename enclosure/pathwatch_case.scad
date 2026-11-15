/*
 * PathWatch enclosure — parametric, for 3D printing.
 *
 * Holds one etched PCB. Designed for a motorcycle, which drives nearly every
 * decision here:
 *
 *  - The GPS patch sits under a THINNED WINDOW, not an open hole. 2 mm of
 *    PLA/PETG is effectively transparent at 1.575 GHz, while an opening would
 *    let in rain and road spray. You lose nothing and keep the board dry.
 *
 *  - The IMU boss is solid and bolts straight through to the base. The
 *    accelerometer must be rigidly coupled to the frame or it measures the
 *    enclosure flexing instead of the road, and every severity reading
 *    becomes meaningless.
 *
 *  - The lid has a tongue-and-groove lip. Not waterproof, but it sheds
 *    driven rain far better than a flat butt joint.
 *
 * Render:   openscad -o case.stl -D part=\"base\" pathwatch_case.scad
 *           openscad -o lid.stl  -D part=\"lid\"  pathwatch_case.scad
 *
 * ALL dimensions below are assumptions until the PCB exists. Measure the
 * etched board and correct them before printing anything.
 */

part = "both";            // "base" | "lid" | "both"
$fn = 48;

/* ---- PCB (MEASURE AND CORRECT) ------------------------------------- */
pcb_w        = 80;        // X
pcb_d        = 60;        // Y
pcb_t        = 1.6;       // standard copper-clad thickness
pcb_clear    = 0.6;       // slip fit around the board
standoff_h   = 6;         // clearance beneath for solder joints
standoff_d   = 6;
screw_d      = 2.6;       // tapping size for M3 self-tappers
hole_inset   = 4;         // mounting hole centres from the PCB corners

/* ---- Tallest thing on the board ------------------------------------ */
comp_h       = 22;        // ESP32 on headers is the usual worst case

/* ---- Shell --------------------------------------------------------- */
wall         = 2.4;       // 3 perimeters at 0.4 mm nozzle
floor_t      = 2.4;
lid_t        = 2.4;
corner_r     = 4;
lip_h        = 3;         // tongue-and-groove depth
lip_t        = 1.2;

/* ---- GPS window ---------------------------------------------------- */
// Position is the patch CENTRE relative to the PCB's bottom-left corner.
gps_x        = 56;
gps_y        = 40;
gps_win      = 24;        // square window, patch is ~15 mm plus margin
gps_win_t    = 1.2;       // thinned roof: signal passes, water does not
gps_open     = false;     // true = cut straight through, as originally asked.
                          // Only do this if the patch is potted or the unit
                          // never sees rain -- 1.2 mm of PLA costs ~0.1 dB.

/* ---- Lid engraving -------------------------------------------------- */
// Engraved 0.6 mm into the outer face, never into the window panel.
credit_names = [
    "J. F. Lordan",
    "D. N. Rosaceña",
    "Z. A. M. Balbin",
    "A. Estrella",
    "M. B. Torres",
];
credit_size   = 3.8;      // strokes stay printable at a 0.4 mm nozzle
credit_lead   = 5.2;      // line spacing
title_text    = "PathWatch";
title_size    = 7;
engrave_depth = 0.6;

/* ---- Cable gland --------------------------------------------------- */
gland_d      = 12;        // PG7 gland, or 7.5 for a bare grommet
gland_z      = 12;        // centre height up the wall

/* ---- Lid fixing ----------------------------------------------------- */
// Friction alone will not hold a lid shut on a motorcycle, so it screws down.
// Where those screw columns live depends on whether the PCB leaves room:
//
//   "ears"     columns bolted onto the OUTSIDE corners. Costs 10 mm of width
//              and 10 mm of depth, but the board stays a plain rectangle.
//   "internal" columns INSIDE the corners, fully enclosed. Needs a ~6 x 6 mm
//              notch filed out of each PCB corner -- free if you are etching
//              the board yourself, impossible once it is etched.
boss_mode    = "ears";    // "ears" | "internal"
ear_r        = 5;
ear_off      = 1;         // ear centre, outside the corner
boss_r       = 4;         // internal column radius
boss_in      = wall + 4 - 1.5;  // internal column centre, from the outer face
lid_screw_d  = 3.2;       // M3 clearance through the lid
ear_pilot_d  = 2.6;       // tapping size, blind in the base

/* ---- Frame mounting ------------------------------------------------ */
// Belt loops. The slot runs VERTICALLY through the lug, so a strap passes up
// through it, over the lid and down the other side -- clamping the box, the
// lid and the frame together in one pass.
//
// It cannot run horizontally into the wall, which is what the first version
// did. The lug sits flat against the shell, so a hole through its thickness
// has nothing on the far side to emerge from: it is a blind pocket that looks
// like a slot and holds nothing.
strap_w      = 16;        // strap width (16 mm webbing or velcro)
strap_slot   = 3.2;       // slot opening; 2.5 is ample for zip ties
strap_t      = 8;         // lug thickness in X: the slot plus 2.4 each side
strap_lug_y  = strap_w + 8;
strap_lug_h  = 12;        // how far up the wall the lug reaches

inner_w = pcb_w + 2*pcb_clear;
inner_d = pcb_d + 2*pcb_clear;
inner_h = standoff_h + pcb_t + comp_h;
outer_w = inner_w + 2*wall;
outer_d = inner_d + 2*wall;

// In "internal" mode the screw columns land on top of the PCB's own corner
// mounting holes. Caught here rather than discovered after a print.
assert(boss_mode != "internal" || hole_inset >= 7.5,
       "boss_mode=\"internal\": move the PCB mounting holes to >= 7.5 mm from each corner.");

/// Rounded slot, extruded along Z, centred on the origin in XY.
module slot_z(w, l, h) {
    hull() for (dy = [-(l-w)/2, (l-w)/2])
        translate([0, dy, 0]) cylinder(d=w, h=h, $fn=24);
}

module rrect(w, d, h, r) {
    hull() for (x = [r, w-r], y = [r, d-r]) translate([x, y, 0]) cylinder(r=r, h=h);
}

fix_r = (boss_mode == "internal") ? boss_r : ear_r;

// The four lid-screw positions, wherever they happen to live.
module ears() {
    xs = (boss_mode == "internal") ? [boss_in, outer_w - boss_in]
                                   : [-ear_off, outer_w + ear_off];
    ys = (boss_mode == "internal") ? [boss_in, outer_d - boss_in]
                                   : [-ear_off, outer_d + ear_off];
    for (x = xs, y = ys) translate([x, y, 0]) children();
}

// Added after the shell is cut, so the lid groove does not slice through them.
module fixings() {
    ears() difference() {
        cylinder(r=fix_r, h=floor_t + inner_h);
        translate([0, 0, floor_t + inner_h - 11]) cylinder(d=ear_pilot_d, h=11.1);
    }
}

module standoffs() {
    for (x = [hole_inset, pcb_w-hole_inset], y = [hole_inset, pcb_d-hole_inset])
        translate([wall+pcb_clear+x, wall+pcb_clear+y, floor_t]) difference() {
            cylinder(d=standoff_d, h=standoff_h);
            translate([0,0,-0.1]) cylinder(d=screw_d, h=standoff_h+0.2);
        }
}

module base() {
    difference() {
        union() {
            rrect(outer_w, outer_d, floor_t + inner_h, corner_r);
            // Strap slots, so the case clamps to the frame rather than
            // relying on adhesive that vibration will defeat.
            for (y = [outer_d*0.25, outer_d*0.75], sx = [-strap_t, outer_w])
                translate([sx, y - strap_lug_y/2, 0])
                    cube([strap_t, strap_lug_y, strap_lug_h]);
        }
        // cavity
        translate([wall, wall, floor_t]) rrect(inner_w, inner_d, inner_h + 1, max(corner_r-wall, 0.1));
        // groove for the lid tongue
        translate([wall - lip_t/2, wall - lip_t/2, floor_t + inner_h - lip_h])
            difference() {
                rrect(inner_w + lip_t, inner_d + lip_t, lip_h + 1, corner_r);
                translate([lip_t, lip_t, -0.5])
                    rrect(inner_w - lip_t, inner_d - lip_t, lip_h + 2, corner_r);
            }
        // cable gland
        translate([outer_w/2, -1, floor_t + gland_z])
            rotate([-90,0,0]) cylinder(d=gland_d, h=wall+2);
        // Strap slots: straight down through the lug, open at both ends.
        for (y = [outer_d*0.25, outer_d*0.75], sx = [-strap_t, outer_w])
            translate([sx + strap_t/2, y, -1])
                slot_z(strap_slot, strap_w, strap_lug_h + 2);
    }
    standoffs();
    fixings();
}

module lid() {
    wx = wall + pcb_clear + gps_x - gps_win/2;   // window corner, lid coords
    wy = wall + pcb_clear + gps_y - gps_win/2;
    difference() {
        union() {
            rrect(outer_w, outer_d, lid_t, corner_r);
            if (boss_mode == "ears") ears() cylinder(r=ear_r, h=lid_t);
            // tongue
            translate([wall, wall, -lip_h])
                difference() {
                    rrect(inner_w, inner_d, lip_h, max(corner_r-wall, 0.1));
                    translate([lip_t, lip_t, -0.5])
                        rrect(inner_w - 2*lip_t, inner_d - 2*lip_t, lip_h+1, max(corner_r-wall-lip_t, 0.1));
                }
        }
        // GPS window: a thinned panel, NOT a hole.
        // Pocketed from UNDERNEATH: the outer face stays unbroken, so there
        // is no square tray on top of the lid for rain to sit in. Print the
        // lid outer-face-down and this cavity opens upward -- no bridging.
        translate([wall + pcb_clear + gps_x - gps_win/2,
                   wall + pcb_clear + gps_y - gps_win/2,
                   -lip_h - 1])
            cube([gps_win, gps_win, lip_h + 1 + lid_t - (gps_open ? 0 : gps_win_t)]);
        // Window outline, engraved just OUTSIDE the panel's footprint. The
        // panel is only gps_win_t thick; cutting 0.6 mm of lettering or
        // border into it would leave half that over the antenna, which is
        // both the weakest point of the lid and the one that must stay
        // watertight. So the window is marked, never engraved.
        translate([0, 0, lid_t - 0.6]) difference() {
            translate([wx - 2.4, wy - 2.4, 0]) cube([gps_win + 4.8, gps_win + 4.8, 0.7]);
            translate([wx - 1.2, wy - 1.2, -0.1]) cube([gps_win + 2.4, gps_win + 2.4, 0.9]);
        }
        // Team credits, down the left of the window. Right-aligned so the
        // column has a straight edge against the window border.
        translate([0, 0, lid_t - engrave_depth])
            linear_extrude(engrave_depth + 0.1)
                for (i = [0 : len(credit_names) - 1])
                    translate([wx - 4.6,
                               wy + gps_win/2 + ((len(credit_names) - 1) / 2 - i) * credit_lead])
                        text(credit_names[i], size = credit_size,
                             halign = "right", valign = "center");

        // Project name, centred along the bottom edge.
        translate([outer_w/2, 5, lid_t - engrave_depth])
            linear_extrude(engrave_depth + 0.1)
                text(title_text, size = title_size,
                     halign = "center", valign = "baseline");

        // lid screws
        ears() translate([0, 0, -0.1]) cylinder(d=lid_screw_d, h=lid_t + 0.2);
        // Internal columns run the full height, so the tongue is relieved
        // around them rather than crashing into them.
        if (boss_mode == "internal")
            ears() translate([0, 0, -lip_h - 0.1])
                cylinder(r=fix_r + 0.3, h=lip_h + 0.1);
        // Engraved, not raised: the outer face is the bed face when printing.
        translate([wx + gps_win/2, wy - 3.4, lid_t - 0.6])
            linear_extrude(0.7) text("GPS UP", size=4, halign="center", valign="top");
    }
}

if (part == "base") base();
else if (part == "lid") translate([0,0,lid_t]) rotate([180,0,0]) lid();
else { base(); translate([0, outer_d + 10, 0]) lid(); }
