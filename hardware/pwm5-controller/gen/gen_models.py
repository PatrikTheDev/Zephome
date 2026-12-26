"""Generate simplified 3D models of the DEGSON DG128-5.0 terminal blocks (2 and 3 pins) into lib/pwm5.3dshapes/.

Only needed when the terminal changes: the STEP files are kept in lib/, and build.sh does not run this.
  uv run --no-project --python 3.12 --with build123d python gen_models.py

Dimensions: DEGSON customer drawing 200104821 rev 00 (DG128-5.0-XXP-1Y-1000A&Z(H)), checked against DEGSON's STEP model.
Frame: pin 1 at the origin, further pins towards +X, wire entry towards -Y, Z = 0 on the PCB.
"""
import os

from build123d import Box, Color, Compound, Cylinder, Plane, Polyline, Pos, export_step, extrude, make_face

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "lib", "pwm5.3dshapes")
PITCH, FRONT, BACK, HEIGHT = 5.0, 5.2, 5.0, 14.0


def block(n):
    length = PITCH * n
    # side profile in (Y, Z): vertical wire-entry face with a shoulder at 6.7 mm, sloped back above 4.8 mm
    pts = [(-FRONT, 0), (BACK, 0), (BACK, 4.8), (2.7, HEIGHT), (-3.2, HEIGHT), (-4.3, 7.6), (-FRONT, 6.7), (-FRONT, 0)]
    body = extrude(make_face(Plane.YZ * Polyline(*pts)), length)
    body = Pos(-PITCH / 2, 0, 0) * body
    metal = []
    for i in range(n):
        x = i * PITCH
        body -= Pos(x, -FRONT, 4.2) * Box(3.4, 6.0, 4.8)                       # wire entry
        body -= Pos(x, -0.2, HEIGHT) * Cylinder(2.05, 5.0)                      # screw well
        metal.append(Pos(x, -0.2, HEIGHT - 3.0) * Cylinder(1.95, 2.0) - Pos(x, -0.2, HEIGHT - 2.0) * Box(4.2, 0.6, 0.8))
        metal.append(Pos(x, 0, -3.5 / 2 + 0.5) * Box(0.8, 0.8, 4.5))            # pin, 3.5 mm below the housing
    # interlocking tabs on the pin 1 side
    for y in (-3.8, 3.3):
        body += Pos(-PITCH / 2 - 0.57 / 2, y, 3.35) * Box(0.57, 0.8, 6.7)
    body.color, body.label = Color(0.10, 0.45, 0.20), "housing"
    for m in metal:
        m.color, m.label = Color(0.75, 0.75, 0.72), "metal"
    return Compound(label=f"DG128-5.0-{n:02d}P", children=[body, *metal])


if __name__ == "__main__":
    for n in (2, 3):
        path = os.path.join(OUT, f"DG128-5.0-{n:02d}P.step")
        c = block(n)
        export_step(c, path)
        print("wrote", os.path.normpath(path), c.bounding_box())
