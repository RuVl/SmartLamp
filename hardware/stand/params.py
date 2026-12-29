"""Every dimension the stands depend on, in millimetres.

MEASURED comes from docs/sim-calibration.md or a part's datasheet. ASSUMED was never
measured on the real lamp: print gauge.stl and coupon.stl first and correct it here.
"""

# --- the lamp -----------------------------------------------------------------------
SHADE_OD = 100.0        # MEASURED by camera; the shop lists 100 too
SHADE_H = 202.8         # MEASURED by camera
SHADE_WALL = 2.5        # ASSUMED: glass, 2-3 mm
SHADE_TOP_HOLE = 42.0   # shop listing: the E27 hole, on top in this lamp
MATRIX_R = 27.1         # MEASURED
MATRIX_ROW0_Z = 26.4    # MEASURED from the shade's lower edge
PIPE_OD = 50.0          # owner's notes: PP-H drain pipe
PIPE_WALL = 1.8         # standard for that pipe
PIPE_DROP = 0.0         # ASSUMED: how far the pipe sticks out below the glass (+ is down)

# Masses for the tip angle. The glass is from the shop listing, the rest is estimated.
MASS_SHADE = 0.33
MASS_CORE = 0.25        # ASSUMED: pipe, matrix, plug, wires
LAMP_COG_Z = 103.0      # above the shade's lower edge

# --- the seat for the shade ---------------------------------------------------------
SEAT_CLEAR = 0.6        # ASSUMED, per side: glass varies by about +-1 mm across
LIP_WALL = 3.0          # plastic around the glass
LEDGE_R = 45.0          # the glass stands on the ring from here to the seat wall

# --- the drop-in pipe support, one part shared by every stand -------------------------
SUPPORT_R = 32.0        # socket radius
SUPPORT_SHELF_R = 29.0  # hole below the shelf the support lies on
SUPPORT_T = 3.0
SUPPORT_CLEAR = 0.3     # per side, for both the socket and the pipe

# --- cable, feet, screws ------------------------------------------------------------
CABLE_D = 4.5           # ASSUMED: two-core 5 V lead
PLUG_D = 12.0           # ASSUMED: body of a 5.5x2.1 plug, must pass where a plug is threaded
FOOT_D = 10.0           # self-adhesive silicone bumpers 10 x 2..3 mm
FOOT_RECESS = 1.0
FOOT_OUT = 1.5          # how much of the foot stays outside the recess
M3_THREAD = 2.6         # self-tapping into plastic
M3_FREE = 3.4
M3_HEAD = 6.6           # countersunk head, DIN 7991 / ISO 10642

# --- electronics of the "База" stand ------------------------------------------------
BOARD_L, BOARD_W, BOARD_T = 34.2, 25.6, 1.6   # LOLIN D1 mini, wemos.cc (1.0 also fits)
BOARD_Z = 7.5                                 # board above the floor: wires soldered below
USB_W, USB_H = 13.0, 8.5                      # opening that lets the cable's shell in
JACK_HOLE = 11.6        # ASSUMED: DC-022 5.5x2.1 panel socket, thread 11 mm
JACK_FLANGE = 16.0      # ASSUMED
JACK_WALL = 2.4
TOUCH_W, TOUCH_H, TOUCH_T = 11.0, 15.0, 3.6   # ttp223 board, 15 x 11 mm with parts
TOUCH_SKIN = 1.2        # plastic between finger and sensor
CAP_D, CAP_L = 10.5, 14.0                     # 470 uF 10 V, 8 or 10 mm across

BED = 220.0             # printer bed the parts must fit
SEAT_R = SHADE_OD / 2 + SEAT_CLEAR
LIP_R = SEAT_R + LIP_WALL
