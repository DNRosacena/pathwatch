/*
 * PathWatch enclosure — parametric, for 3D printing.
 *
 * Built against the REAL board: asdw.kicad_pcb, 90.52 x 120.49 mm. Every
 * hole position below is read out of that file rather than estimated. What
 * is still an assumption is marked ASSUMED, so it is easy to find and fix.
 *
 * Render:
 *   openscad -o base.stl -D 'part="base"' pathwatch_case.scad
 *   openscad -o lid.stl  -D 'part="lid"'  pathwatch_case.scad
 */

part = "both";            // "base" | "lid" | "both" | "none"
$fn = 48;

/* ===== PCB — measured from asdw.kicad_pcb ============================ */
pcb_w     = 90.52;        // Edge.Cuts rect, X
pcb_d     = 120.49;       // Edge.Cuts rect, Y
pcb_t     = 1.6;
// The board no longer fits the cavity snugly: the lid screw columns stand
// inside the corners, and they need room the PCB used to occupy. So the
// cavity is deliberately oversized and the board is located by its four
// screws rather than by the walls — which is the better way round anyway,
// since it does not depend on print tolerance.
//
// 7.5 mm is the minimum that clears a 4 mm column: the column centre sits
// 4.9 mm from the outer face, the board corner 9.9 mm, giving 7.07 mm centre
// to corner against the 4.5 mm needed.
pcb_margin = 7.5;

// Gap between the battery-bay divider and the board edge. Was zero: the
// board sat flush against the divider. The real hand-cut board measures
// 122 mm long against 120.49 in the file — the artwork (and so the holes)
// is true to the file, but the outline was cut by hand around it, so the
// extra length can be at either end. 3 mm absorbs it.
pcb_gap = 3;

// Mounting holes H1-H4, board coords from the bottom-left corner, Y up.
// Drilled 3.2 mm (M3 clearance), so the screw passes through the board and
// taps into the post beneath it.
pcb_holes  = [[4.50, 4.50], [4.50, 115.99], [86.02, 115.99], [86.02, 4.50]];
standoff_d = 6;
screw_d    = 2.6;         // tapping size for an M3 self-tapper

// ASSUMED: tallest component above the board. The buck is an LM2596 module
// (the footprint on the board is LM2596, not XL4015): 43 x 21 x 14 mm per
// its listing, so ~16 mm above the main board once mounted on its pins.
// 22 keeps headroom over that and over an ESP32 devkit in female headers —
// measure the assembled board before trimming it.
comp_h = 22;

/* ===== Battery ======================================================= */
// CONFIRMED: 2x AA-size 14500 holder, 7.4 V.
//
// The holder stands ON EDGE in a bay along the -Y wall, BESIDE the board
// rather than beneath it. That is the whole point of this arrangement: on
// edge the holder is 31.5 mm tall, which fits inside the internal height the
// PCB stack already needs, so the battery costs no height at all. Lying flat
// underneath, it cost 13 mm and the standoffs had to grow to 19 mm.
//
// It is reached by lifting the lid, so there is no hatch, no extra seam in
// a wall, and the PCB is never disturbed to change cells.
//
// Dimensions are a typical side-by-side 2xAA holder — measure yours, they
// vary by a few mm between makers.
battery    = true;
// MEASURED: holder 58 x 32 x 14, or 17 thick with cells fitted. Cells face
// the hatch, so the 17 is what the bay must clear.
batt_l     = 58.0;        // holder long axis, runs along X
batt_thick = 17.0;        // on edge, with cells in: the bay's depth
batt_tall  = 32.0;        // on edge, this is the vertical dimension
batt_clear = 1.5;         // slack around the holder
batt_rib   = 2.0;         // end ribs, so it cannot slide along the bay
divider_t  = 2.4;         // wall between the bay and the board

// Back to a plain solder-clearance standoff now that nothing lives under
// the board.
standoff_h = 6;

/* ===== Lid openings — positions straight from the PCB file =========== */
// The two big windows take a transparent sheet, so each gets a rebate: the
// sheet drops into the recess and glues to the ledge instead of sitting
// proud where it would catch and peel.
window_rebate_d = 1.2;    // recess depth on the outer face
window_ledge    = 2.0;    // ledge the sheet glues to
sheet_fit       = 0.3;    // slack so the sheet actually drops in

// D1, D2, D3 — 5 mm THT LEDs, standing, so they point at the lid.
led_pos = [[86.17, 75.73], [86.18, 66.02], [86.32, 56.22]];
led_d   = 5.4;            // clearance for a 5 mm dome

// U3, the 0.96" OLED. Module is 26 x 26 with its 4-pin header on the LOWER
// edge (pads at local y = -11.5), so the glass sits in the upper part. The
// window covers that region and deliberately does not open over the header,
// which would only let water in.
// CORRECTED. KiCad's Y axis points down, so the header pads at local
// y = -11.5 are on the HIGH-y side in board coordinates, and the glass is on
// the low-y side — the reverse of what the first version assumed. The KiCad
// 3D view agrees: pins at the top of the module, screen below. Typical
// 0.96" module: active area 21.7 x 11.2, centred ~8 mm from the non-header
// edge; this window covers it with ~2 mm to spare.
// RECTANGLE over the screen. Two estimates of where a 0.96" module's active
// area sits disagree by ~5 mm, so this spans both (board y 5..25) while
// stopping short of the 4 header pins at y = 27.
oled_win_c = [23.50, 15.00];
oled_win   = [25, 20];

// U5, the Adafruit Ultimate GPS, rotated -90, so its 25.4 x 34.3 module
// occupies 34.3 x 25.4 on the board.
// ASSUMED: the footprint carries no marking for the ceramic patch, so the
// window covers most of the module and the patch is clear wherever it sits.
gps_win_c = [66.25, 26.11];
// SQUARE over the 15 mm ceramic patch, centred on the module — the KiCad 3D
// view shows the patch near the module's centre. 24 mm covers it even if it
// sits up to 4.5 mm off centre.
gps_win   = [24, 24];

/* ===== Shell ========================================================= */
wall     = 2.4;           // 3 perimeters at a 0.4 mm nozzle
floor_t  = 2.4;
lid_t    = 2.4;
corner_r = 4;
// Lid lip: a ring hanging 3 mm down INSIDE the base's walls, locating the
// lid and shedding water past the joint. It used to be the cavity's exact
// outline — zero clearance, which a printed lid can never be pressed into,
// and a collision check cannot see (touching faces share no volume).
lip_h    = 3;             // how far the lip hangs down into the base
lip_t    = 1.6;           // lip thickness: 4 lines at a 0.4 mm nozzle
lip_fit  = 0.3;           // clearance each side, lip to wall: FDM needs it

/* ===== Power switch ================================================== */
// KCD1-101 rocker, 19.0 x 13.0 mm panel cutout. On the TOP wall (-Y), at the
// right-hand end, beyond the battery hatch. Its body protrudes ~20 mm inboard
// into the bay, which is clear of the PCB (that starts 22.8 mm in).
// Snap-in round rocker (datasheet): panel cutout Ø20 with a 2.2 mm key
// notch, Ø23 bezel outside, Ø19.8 body behind, panel 1.0-2.5 mm thick — the
// 2.4 mm wall is in range. Spring clips, no nut, which is what lets it fit.
switch_d       = 20.4;       // Ø20 cutout + 0.4: printed holes come out small
switch_key_w   = 2.4;        // 2.2 notch + clearance
switch_key_r   = 11.2;       // notch reaches 1 mm past the circle (21 overall)
switch_bezel_d = 23;
switch_body_r  = 9.9 + 1.5;  // Ø19.8 body, plus room for the clips to spring
// Key notch at the TOP: that turns the three terminals into a horizontal row
// at z = 17, 7 mm above the board surface, instead of one terminal dangling
// down toward it.
// switch_x is derived further down, after bay_cx and hatch_cover exist —
// OpenSCAD assigns top-level variables in order, and referencing one before
// it is defined yields undef with only a warning.
switch_z   = 17;

/* ===== Debug / power cable hole ====================================== */
// On the SWITCH side of the case, at the middle of that wall.
//
// "Switch side" rather than left or right on purpose: this model's Y axis
// runs opposite to the hand sketch, so the two disagree about which wall is
// which. The switch sits at x = 90 against the x = outer_w wall, and that is
// the wall this hole shares.
//
// The middle is the only place it can go: the two strap lugs occupy
// y 26.3..50.3 and y 102.9..126.9, so a hole anywhere in those spans would
// be drilled straight through a lug. That leaves y 50.3..102.9, and the
// midpoint of the wall sits comfortably inside it.
cable_d = 16;   // 12 collided with the USB-C plug's moulded housing

/* ===== Lid fixing ==================================================== */
// Internal columns only. Nothing protrudes, the screws are fully enclosed,
// and there are no ears to snag. Paid for with pcb_margin above.
boss_r      = 4;
boss_in     = wall + 4 - 1.5;   // column centre, from the outer face
lid_screw_d = 3.2;              // M3 clearance through the lid
boss_pilot_d = 2.6;             // tapping size, blind in the base

/* ===== Frame mounting ================================================ */
// Belt loops: the slot runs vertically through the lug so a strap passes up
// through it, over the lid and down the other side. Cut horizontally it
// would be a blind pocket — the lug sits flat against the shell, so there is
// nothing on the far side to come out of.
strap_w     = 16;
strap_slot  = 3.2;
strap_t     = 8;
strap_lug_y = strap_w + 8;
strap_lug_h = 12;

/* ===== Lid engraving ================================================= */
credit_names = [
    "J. F. Lordan",
    "D. N. Rosaceña",
    "Z. A. M. Balbin",
    "A. Estrella",
    "M. B. Torres",
];
credit_pos    = [10, 100]; // block centre: the band between OLED window and title
credit_size   = 4.5;
credit_lead   = 6.2;
title_text    = "PathWatch";
title_size    = 7;
engrave_depth = 0.6;

/* ===== Derived ======================================================= */
bay_d   = battery ? batt_thick + batt_clear : 0;   // bay depth in Y
bay_gap = battery ? bay_d + divider_t : 0;         // bay plus its divider

// Extra width on the switch side only. The switch's Ø23 bezel has to sit
// on flat wall beside the hatch cover, and its body has to clear the corner
// screw column inside; at the plain PCB width it did neither. The board
// stays put, the switch-side margin just grows.
switch_side_extra = 4;
inner_w = pcb_w + 2*pcb_margin + switch_side_extra;
// The bay takes the place of the board's -Y margin rather than adding to it,
// so the two -Y screw columns stand in the bay's corners, clear of the
// holder, and the case grows only by what the battery actually occupies.
inner_d = bay_gap + pcb_gap + pcb_d + pcb_margin;
// Tall enough for the PCB stack or for the holder on edge, whichever wins.
inner_h = max(standoff_h + pcb_t + comp_h, battery ? batt_tall + 1.5 : 0);
outer_w = inner_w + 2*wall;
outer_d = inner_d + 2*wall;
cable_y = outer_d/2;
// High on the wall: centre z = 24, so the hole's top sits ~3 mm under the lid
// groove (z = 32.9). Any higher and it starts eating the groove.
cable_z = 24;

// Deliberately off-centre: the switch needs the right-hand end of this wall.
// 41 puts the bay's left end rib just clear of the corner lid column, which
// now doubles as the hatch's left screw anchor (see hatch_screw_xl).
bay_cx  = 41;
bay_y0  = wall;
// Divider spans the holder plus its two end ribs, leaving a gap at each end
// for the battery leads to pass into the main cavity.
bay_div_l = batt_l + batt_clear + 2*batt_rib;
// Lead slot through the bay's SWITCH-SIDE END RIB — the wall at the end of
// the holder that faces the switch — so the leads run straight to the switch
// and never toward the board. Not through the divider: that faces the PCB.
// Rounded, not square: a sharp corner is where insulation chafes through on
// a vehicle that vibrates for hours.
wire_slot_y  = 8;                          // across the rib, in Y
wire_slot_zh = 12;                         // tall, in Z
wire_slot_rx = bay_cx + (batt_l + batt_clear + batt_rib)/2;   // rib centre x
wire_slot_yc = wall + 13.1;   // y 11.5..19.5: clear of the screw post (to 10.4)
wire_slot_zc = floor_t + batt_tall/2;

/* ---- Battery hatch, TOP wall (-Y) ------------------------------------
 * The holder stays put; this exposes the face its cells clip into, so you
 * pop the cells out rather than withdraw the holder.
 *
 * That is what makes the hatch possible at all. The lid groove starts at
 * z = 32.4, so an opening in this wall can only be ~28 mm tall — less than
 * the 31.5 mm holder. A 14500 cell is 14 mm across and lifts straight out.
 */
hatch_open    = [58, 29];      // floor to z = 31.4, 1.5 under the lid groove
hatch_cover_h = 33.6;
hatch_t       = 2.4;
hatch_plug_t  = 1.5;           // spigot nesting in the opening
// LEFT screw goes into the corner lid column, which is solid at this height
// (its own pilot only runs 11 mm down from the top). Offset 1.6 mm toward the
// opening so the cover stays on flat wall rather than the rounded corner.
// RIGHT screw keeps its own post, clear of the holder's end.
hatch_screw_xl = boss_in + 1.6;
hatch_screw_xr = bay_cx + 34.5;
hatch_cover_x0 = hatch_screw_xl - 4.2;
hatch_cover_x1 = hatch_screw_xr + 4.5;
hatch_screw_d = 3.4;
hatch_pilot_d = 2.6;

// Switch sits on flat wall 1 mm clear of the hatch cover's edge.
switch_x = hatch_cover_x1 + 1 + switch_bezel_d/2;

// Board coords -> case inner coords. Asymmetric in Y now: the battery bay
// sits between the -Y wall and the board.
function b2c(p) = [wall + pcb_margin + p[0], wall + bay_gap + pcb_gap + p[1]];

/* ===== Primitives ==================================================== */
module rrect(w, d, h, r) {
    hull() for (x = [r, w-r], y = [r, d-r]) translate([x, y, 0]) cylinder(r=r, h=h);
}

/// Rounded rectangle centred on the origin.
module rrect_c(w, d, h, r) {
    translate([-w/2, -d/2, 0]) rrect(w, d, h, r);
}

/// Rounded slot, extruded along Z, centred on the origin in XY.
module slot_z(w, l, h) {
    hull() for (dy = [-(l-w)/2, (l-w)/2])
        translate([0, dy, 0]) cylinder(d=w, h=h, $fn=24);
}

/// The four lid-screw positions.
module bosses() {
    for (x = [boss_in, outer_w - boss_in], y = [boss_in, outer_d - boss_in])
        translate([x, y, 0]) children();
}

/// Added after the shell is cut, so the lid groove does not slice through.
module fixings() {
    bosses() difference() {
        cylinder(r=boss_r, h=floor_t + inner_h);
        translate([0, 0, floor_t + inner_h - 11]) cylinder(d=boss_pilot_d, h=11.1);
    }
}

/// The hatch cover's RIGHT screw post, against the TOP wall. (The left screw
/// uses the corner lid column.) Pilots are cut in base(), after everything
/// is unioned, so the same cut reaches into the corner column too.
module hatch_posts() {
    if (battery)
        // wall + 3.5, not wall + 4: sunk 0.5 mm into the wall. Exactly tangent,
        // the post touched the wall along a single line, which is degenerate
        // geometry — the export came out non-manifold.
        translate([hatch_screw_xr, wall + 3.5, floor_t])
            cylinder(r = 4, h = hatch_open[1]);
}

/// The removable battery cover, lying in the XZ plane against the TOP wall.
module hatch() {
    zc = floor_t + hatch_open[1]/2;
    difference() {
        union() {
            translate([(hatch_cover_x0 + hatch_cover_x1)/2, 0, zc]) rotate([90, 0, 0])
                rrect_c(hatch_cover_x1 - hatch_cover_x0, hatch_cover_h, hatch_t, 3);
            translate([bay_cx, hatch_t, zc]) rotate([90, 0, 0])
                rrect_c(hatch_open[0] - 0.5, hatch_open[1] - 0.5, hatch_plug_t, 2);
        }
        for (x = [hatch_screw_xl, hatch_screw_xr])
            translate([x, hatch_t + 1, zc]) rotate([90, 0, 0])
                cylinder(d = hatch_screw_d, h = hatch_t + hatch_plug_t + 3);
    }
}

module standoffs() {
    for (h = pcb_holes) {
        c = b2c(h);
        translate([c[0], c[1], floor_t]) difference() {
            cylinder(d=standoff_d, h=standoff_h);
            translate([0, 0, -0.1]) cylinder(d=screw_d, h=standoff_h + 0.2);
        }
    }
}

/// The battery bay: a divider wall plus two end ribs. The -Y wall and the
/// divider hold the holder front and back; the ribs stop it sliding along
/// the bay. Open at the top, so it lifts straight out.
///
/// The divider spans ONLY the holder, not the full width. The gaps it leaves
/// at each end are the route for the battery leads — run wall to wall, it
/// sealed the cells into a box with no way out for their own wires.
module battery_bay() {
    if (battery) difference() {
        union() {
            translate([bay_cx - bay_div_l/2, wall + bay_d, floor_t])
                cube([bay_div_l, divider_t, inner_h - 0.4]);
            for (sx = [-1, 1])
                translate([bay_cx + sx*(batt_l + batt_clear + batt_rib)/2 - batt_rib/2,
                           bay_y0, floor_t])
                    // stop 0.5 mm under the lid lip: at full holder height
                    // (34.4) they rose 1.5 mm into it and the lid would
                    // not seat. 30 mm of rib still holds a 32 mm holder.
                    cube([batt_rib, bay_d, inner_h - lip_h - 0.5]);
        }
        // lead slot, through the switch-side end rib (along X)
        translate([wire_slot_rx - batt_rib/2 - 1, wire_slot_yc, wire_slot_zc])
            hull() for (dz = [-(wire_slot_zh - wire_slot_y)/2,
                               (wire_slot_zh - wire_slot_y)/2])
                translate([0, 0, dz]) rotate([0, 90, 0])
                    cylinder(d = wire_slot_y, h = batt_rib + 2, $fn = 24);
    }
}

/* ===== Base ========================================================== */
module base_body() {
    difference() {
        union() {
            rrect(outer_w, outer_d, floor_t + inner_h, corner_r);
            for (y = [outer_d*0.25, outer_d*0.75], sx = [-strap_t, outer_w])
                translate([sx, y - strap_lug_y/2, 0])
                    cube([strap_t, strap_lug_y, strap_lug_h]);
        }
        // cavity
        translate([wall, wall, floor_t])
            rrect(inner_w, inner_d, inner_h + 1, max(corner_r - wall, 0.1));
        // BOTTOM wall (+Y): no holes at all.
        // Battery hatch, TOP wall (-Y). Sill flush with the cavity floor;
        // the top stops short of the lid groove at z = 32.4.
        translate([bay_cx, -1, floor_t + hatch_open[1]/2]) rotate([-90, 0, 0])
            rrect_c(hatch_open[0], hatch_open[1], wall + 2, 2);
        // rocker switch, TOP wall (-Y), right-hand end
        translate([switch_x, -1, switch_z]) rotate([-90, 0, 0])
            cylinder(d = switch_d, h = wall + 2);
        translate([switch_x - switch_key_w/2, -1, switch_z])
            cube([switch_key_w, wall + 2, switch_key_r]);
        // cable hole, switch-side wall, mid-way between the strap lugs
        translate([outer_w - wall - 1, cable_y, cable_z]) rotate([0, 90, 0])
            cylinder(d = cable_d, h = wall + 2);
        // strap slots, straight down through the lug, open at both ends
        for (y = [outer_d*0.25, outer_d*0.75], sx = [-strap_t, outer_w])
            translate([sx + strap_t/2, y, -1])
                slot_z(strap_slot, strap_w, strap_lug_h + 2);
    }
    standoffs();
    fixings();
    battery_bay();
    hatch_posts();
}

/// The base, with the hatch screw pilots cut last — they have to pass through
/// the wall and into the corner column and the right post, all of which are
/// added after the shell's own difference().
module base() {
    difference() {
        base_body();
        for (x = [hatch_screw_xl, hatch_screw_xr])
            translate([x, -1, floor_t + hatch_open[1]/2]) rotate([-90, 0, 0])
                cylinder(d = hatch_pilot_d, h = wall + 10);   // runs past the post
    }
}

/* ===== Lid =========================================================== */
/// A through opening plus a rebate on the OUTER face for the clear sheet.
module window(centre, size) {
    c = b2c(centre);
    translate([c[0], c[1], 0]) {
        translate([0, 0, (lid_t - lip_h - 2)/2])
            cube([size[0], size[1], lip_h + lid_t + 2], center = true);
        translate([0, 0, lid_t - window_rebate_d/2 + 0.01])
            cube([size[0] + 2*window_ledge + sheet_fit,
                  size[1] + 2*window_ledge + sheet_fit,
                  window_rebate_d + 0.02], center = true);
    }
}

module lid() {
    difference() {
        union() {
            rrect(outer_w, outer_d, lid_t, corner_r);
            translate([wall + lip_fit, wall + lip_fit, -lip_h])
                difference() {
                    rrect(inner_w - 2*lip_fit, inner_d - 2*lip_fit, lip_h,
                          max(corner_r - wall - lip_fit, 0.1));
                    translate([lip_t, lip_t, -0.5])
                        rrect(inner_w - 2*lip_fit - 2*lip_t, inner_d - 2*lip_fit - 2*lip_t,
                              lip_h + 1, max(corner_r - wall - lip_fit - lip_t, 0.1));
                }
        }
        window(gps_win_c,  gps_win);
        window(oled_win_c, oled_win);

        for (p = led_pos) {
            c = b2c(p);
            translate([c[0], c[1], -lip_h - 1])
                cylinder(d=led_d, h=lip_h + lid_t + 2);
        }

        bosses() translate([0, 0, -0.1]) cylinder(d=lid_screw_d, h=lid_t + 0.2);

        // The columns run full height, so the tongue is relieved around them
        // rather than crashing into them.
        bosses() translate([0, 0, -lip_h - 0.1])
            cylinder(r=boss_r + 0.3, h=lip_h + 0.1);

        // Engraving on the outer face. Printed outer-face-down, so this is
        // the bed face and the lettering comes out crisp, not bridged.
        translate([0, 0, lid_t - engrave_depth])
            linear_extrude(engrave_depth + 0.1)
                for (i = [0 : len(credit_names) - 1])
                    translate([credit_pos[0],
                               credit_pos[1] + ((len(credit_names)-1)/2 - i) * credit_lead])
                        text(credit_names[i], size = credit_size,
                             halign = "left", valign = "center");
        translate([outer_w/2, outer_d - title_size - 6, lid_t - engrave_depth])
            linear_extrude(engrave_depth + 0.1)
                text(title_text, size = title_size,
                     halign = "center", valign = "baseline");
    }
}

/// Fit-check: the four standoffs exactly as in the base, joined by a thin
/// frame. Prints in well under an hour and proves the real board screws down
/// before committing to the full base. Board coords, origin at H3.
module fitcheck() {
    bar = 8; t = 2;
    for (i = [0:3]) {
        a = pcb_holes[i]; b = pcb_holes[(i+1) % 4];
        hull() for (q = [a, b]) translate([q[0], q[1], 0]) cylinder(d = bar, h = t);
    }
    for (h = pcb_holes)
        translate([h[0], h[1], t]) difference() {
            cylinder(d = standoff_d, h = standoff_h);
            translate([0, 0, -t - 0.1]) cylinder(d = screw_d, h = standoff_h + t + 0.2);
        }
}

if      (part == "fitcheck") fitcheck();
// Printed outer face down, spigot up: no supports, smooth outside face.
else if (part == "hatch") translate([0, 0, hatch_t]) rotate([90, 0, 0]) hatch();
else if (part == "base")  base();
else if (part == "lid")   translate([0, 0, lid_t]) rotate([180, 0, 0]) lid();
else if (part == "both")  { base(); translate([0, outer_d + 10, 0]) lid(); }
