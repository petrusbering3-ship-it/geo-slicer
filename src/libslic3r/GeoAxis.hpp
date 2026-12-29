#ifndef slic3r_GeoAxis_hpp_
#define slic3r_GeoAxis_hpp_

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "admesh/stl.h"

namespace Slic3r {

// Geo Slicer: printing with X, Y and Z moving together.
//
// The model is bent with the inverse of a smooth height field, cut into flat layers as usual,
// and the finished G-code is bent back. So walls, infill and supports all come from the normal slicer,
// and the printed part keeps its true shape.
//
//   z(x, y, L) = L + weight(L) * offset(x, y)
//
// L is the height of a flat layer. The first layers stay flat, so the part still sticks to the plate.
enum class AxisShape { Flat, FollowTop, Waves, Dome, Tilt };

struct AxisSettings
{
    // Off: flat layers. Auto: follow the top surface where that is safe and makes it smoother.
    enum Mode { Off, Auto, FollowTop, Waves, Dome, Tilt };
    Mode   mode      = Off;
    double bend      = 1.5;  // mm, the most a layer may leave its flat height
    double max_angle = 10.;  // degrees, the steepest a layer may get
    double direction = 0.;   // degrees, for waves and tilt
    double start     = 0.;   // mm, layers below stay flat. Never less than FLAT_BOTTOM
    double end       = 0.;   // mm, layers above are flat again, for waves, dome and tilt. 0 is the top of the model
    int    waves     = 0;    // whole waves across the model. 0 chooses by size
    double thickness = 0.35; // how much thicker or thinner a layer may get, at most MAX_THICKNESS
    double step      = 1.;   // mm, the length of the straight pieces that a curved line is made of
};

class AxisField
{
public:
    // Hard limits. With no more than MAX_BEND above the nozzle tip, only the nozzle itself can be near the print.
    // The A2L nozzle sticks 4.76 mm out of the hotend, so a neighbour that is 3 mm higher only ever meets the nozzle cone.
    static constexpr double MAX_BEND       = 3.0;
    static constexpr double MAX_WAVE       = 1.75; // shapes that also rise above the flat height
    static constexpr double MAX_ANGLE      = 15.;
    static constexpr double MAX_THICKNESS  = 0.35; // layers get at most this much thicker or thinner
    static constexpr double FLAT_BOTTOM    = 0.8;  // mm

    // The mesh is in the coordinates of the object: z = 0 is the plate.
    static std::shared_ptr<const AxisField> detect(const indexed_triangle_set &its, const AxisSettings &settings);

    bool               active() const { return m_shape != AxisShape::Flat; }
    AxisShape          shape() const { return m_shape; }
    double             bend() const { return m_bend; }
    // How far printed parts may stand above the flat height of the layer.
    double             rise() const { return m_shape == AxisShape::Flat || m_shape == AxisShape::FollowTop ? 0. : m_bend; }
    double             angle() const { return m_angle; }
    // Areas compared with the whole top: what turns from steps into smooth, and which flat faces would get steps.
    double             gain() const { return m_gain; }
    double             loss() const { return m_loss; }
    const std::string &reason() const { return m_reason; } // English, for the user

    double z(double x, double y, double L) const;          // flat height -> real height
    double flat(double x, double y, double z) const;       // real height -> flat height
    double stretch(double x, double y, double L) const;    // local layer height / flat layer height
    bool   bends(double L) const { return active() && weight(L) != 0.; } // false where the layer is flat
    double step() const { return m_step; }
    double height() const { return m_height; }
    // No layer up to L reaches higher than this, anywhere.
    double clear(double L) const { return active() ? L + rise() * weight(L) : L; }

    // Bend a mesh the opposite way. Long edges are split first, on both sides alike, so no gaps open.
    indexed_triangle_set flatten(const indexed_triangle_set &its) const;

private:
    double offset(double x, double y) const;
    double weight(double L) const;
    double dweight(double L) const;
    void   score(const indexed_triangle_set &its);
    bool   build_top(const indexed_triangle_set &its, double bend, double tan_max);

    AxisShape          m_shape = AxisShape::Flat;
    double             m_bend = 0., m_angle = 0., m_gain = 0., m_loss = 0.;
    std::string        m_reason;
    double             m_x0 = 0., m_y0 = 0., m_x1 = 0., m_y1 = 0., m_height = 0.;
    double             m_cx = 0., m_cy = 0., m_ca = 1., m_sa = 0., m_half = 1., m_radius = 1., m_k = 1.;
    double             m_from = 0., m_span = 1., m_to = 0.; // the weight rises from m_from over m_span, and falls to 0 at m_to
    double             m_cell = 1., m_step = 1.;
    int                m_nx = 0, m_ny = 0;
    std::vector<float> m_grid;
};

// Bends finished G-code. Feed it the text in order, any number of lines at a time.
class AxisGCode
{
public:
    // shift: where the object's origin sits in G-code coordinates. max_z_speed in mm/s.
    AxisGCode(std::shared_ptr<const AxisField> field, double shift_x, double shift_y, double max_z_speed, bool relative_e);
    std::string process(const std::string &gcode);
    // The steepest move and highest point made so far, for checking.
    double steepest() const { return m_steepest; }

private:
    void line(const char *begin, const char *end, std::string &out);
    void segment(double x, double y, double L, double e, bool has_e, double k, std::string &out);
    void speed(double f, double run, double dz, std::string &out);
    void lift(double z, std::string &out);
    void go_back(double x, double y, double L, std::string &out);

    std::shared_ptr<const AxisField> m_field;
    double m_sx, m_sy, m_max_z_speed;
    double m_x = 0., m_y = 0., m_L = 0., m_e = 0., m_f = 0., m_real = 0., m_sent_f = -1., m_e_out = 0.;
    double m_height = 0.2, m_steepest = 0., m_e_rest = 0.;
    double m_printed = 0.; // the highest flat height printed so far
    bool   m_known_xy = false, m_known_z = false, m_relative_e, m_relative_xyz = false;
    bool   m_lost = false; // the printer's own codes moved the head, so nobody knows where it is
    int    m_raw = 0;
};

} // namespace Slic3r

#endif
