#include "GeoAxis.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <unordered_map>
#include <utility>

namespace Slic3r {

static constexpr double GEO_PI = 3.14159265358979323846;

static double clamp01(double t) { return t < 0. ? 0. : t > 1. ? 1. : t; }
static double smooth(double t) { t = clamp01(t); return t * t * (3. - 2. * t); }
static double dsmooth(double t) { return t <= 0. || t >= 1. ? 0. : 6. * t * (1. - t); }
static double degrees(double tangent) { return std::atan(tangent) * 180. / GEO_PI; }

// ---------- height field ----------

double AxisField::weight(double L) const
{
    double w = smooth((L - m_from) / m_span);
    if (m_shape != AxisShape::FollowTop)
        w *= smooth((m_to - L) / m_span);
    return w;
}

double AxisField::dweight(double L) const
{
    const double up = (L - m_from) / m_span;
    if (m_shape == AxisShape::FollowTop)
        return dsmooth(up) / m_span;
    const double down = (m_to - L) / m_span;
    return (dsmooth(up) * smooth(down) - smooth(up) * dsmooth(down)) / m_span;
}

double AxisField::offset(double x, double y) const
{
    // Outside the object the field fades away, so moves to and from other places on the plate stay smooth.
    const double ox = std::max({m_x0 - x, x - m_x1, 0.}), oy = std::max({m_y0 - y, y - m_y1, 0.});
    const double out = std::sqrt(ox * ox + oy * oy), fade_len = std::max(12., 9. * m_bend);
    if (out >= fade_len)
        return 0.;
    const double fade = out > 0. ? 1. - smooth(out / fade_len) : 1.;
    x = std::clamp(x, m_x0, m_x1);
    y = std::clamp(y, m_y0, m_y1);
    const double u = (x - m_cx) * m_ca + (y - m_cy) * m_sa;
    switch (m_shape) {
    case AxisShape::Waves: return fade * m_bend * std::cos(u * m_k);
    case AxisShape::Tilt:  return fade * m_bend * std::clamp(u / m_half, -1., 1.);
    case AxisShape::Dome:  return fade * m_bend * std::max(-1., 1. - 2. * ((x - m_cx) * (x - m_cx) + (y - m_cy) * (y - m_cy)) / (m_radius * m_radius));
    case AxisShape::FollowTop: {
        const double gx = std::clamp((x - m_x0) / m_cell, 0., double(m_nx - 1)), gy = std::clamp((y - m_y0) / m_cell, 0., double(m_ny - 1));
        const int    i = std::min(int(gx), m_nx - 2), j = std::min(int(gy), m_ny - 2);
        const double fx = gx - i, fy = gy - j;
        const float *row = m_grid.data() + size_t(j) * m_nx + i;
        return fade * ((row[0] * (1. - fx) + row[1] * fx) * (1. - fy) + (row[m_nx] * (1. - fx) + row[m_nx + 1] * fx) * fy);
    }
    default: return 0.;
    }
}

double AxisField::z(double x, double y, double L) const
{
    const double w = active() ? weight(L) : 0.;
    return w == 0. ? L : L + w * offset(x, y);
}

double AxisField::stretch(double x, double y, double L) const
{
    const double d = active() ? dweight(L) : 0.;
    return d == 0. ? 1. : 1. + d * offset(x, y);
}

double AxisField::flat(double x, double y, double real) const
{
    if (!active())
        return real;
    const double q = offset(x, y);
    if (q == 0.)
        return real;
    // z grows with L everywhere, since the slope stays above 1 - MAX_THICKNESS. So bisection always lands.
    double lo = real - std::abs(q) - 1e-6, hi = real + std::abs(q) + 1e-6, L = real;
    for (int i = 0; i < 40; ++i) {
        const double err = L + weight(L) * q - real;
        if (std::abs(err) < 1e-7)
            break;
        (err > 0. ? hi : lo) = L;
        double next = L - err / (1. + dweight(L) * q);
        L = next > lo && next < hi ? next : 0.5 * (lo + hi);
    }
    return L;
}

// Height map of the top, never deeper than bend below the highest point and nowhere steeper than tan_max.
bool AxisField::build_top(const indexed_triangle_set &its, double bend, double tan_max)
{
    const double w = m_x1 - m_x0, h = m_y1 - m_y0;
    m_cell = std::max(0.4, std::max(w, h) / 400.);
    m_nx   = std::max(2, int(std::ceil(w / m_cell)) + 1);
    m_ny   = std::max(2, int(std::ceil(h / m_cell)) + 1);
    const float none = -std::numeric_limits<float>::max();
    std::vector<float> top(size_t(m_nx) * m_ny, none);
    for (const auto &face : its.indices) {
        std::array<double, 9> p;
        for (int k = 0; k < 3; ++k) {
            const auto &v = its.vertices[size_t(face[k])];
            p[k * 3] = (v.x() - m_x0) / m_cell; p[k * 3 + 1] = (v.y() - m_y0) / m_cell; p[k * 3 + 2] = v.z();
        }
        const double area = (p[3] - p[0]) * (p[7] - p[1]) - (p[4] - p[1]) * (p[6] - p[0]);
        if (std::abs(area) < 1e-12)
            continue;
        const int i0 = std::max(0, int(std::ceil(std::min({p[0], p[3], p[6]}) - 1e-6))), i1 = std::min(m_nx - 1, int(std::floor(std::max({p[0], p[3], p[6]}) + 1e-6)));
        const int j0 = std::max(0, int(std::ceil(std::min({p[1], p[4], p[7]}) - 1e-6))), j1 = std::min(m_ny - 1, int(std::floor(std::max({p[1], p[4], p[7]}) + 1e-6)));
        for (int j = j0; j <= j1; ++j) {
            // Only the part of the row inside the triangle, since long thin triangles have huge boxes.
            double lo = i1, hi = i0;
            for (int k = 0; k < 3; ++k) {
                const double *s = &p[k * 3], *t = &p[(k + 1) % 3 * 3], y0 = std::min(s[1], t[1]), y1 = std::max(s[1], t[1]);
                if (y1 < j - 1e-6 || y0 > j + 1e-6)
                    continue;
                const bool   level = y1 - y0 < 1e-5;
                const double at    = level ? s[0] : s[0] + (t[0] - s[0]) * clamp01((j - s[1]) / (t[1] - s[1]));
                lo = std::min({lo, at, level ? t[0] : at});
                hi = std::max({hi, at, level ? t[0] : at});
            }
            for (int i = std::max(i0, int(std::floor(lo - 0.01))); i <= std::min(i1, int(std::ceil(hi + 0.01))); ++i) {
                const double b = ((i - p[0]) * (p[7] - p[1]) - (j - p[1]) * (p[6] - p[0])) / area;
                const double c = ((p[3] - p[0]) * (j - p[1]) - (p[4] - p[1]) * (i - p[0])) / area;
                if (b < -1e-6 || c < -1e-6 || b + c > 1. + 1e-6)
                    continue;
                float &t = top[size_t(j) * m_nx + i];
                t = std::max(t, float(p[2] + b * (p[5] - p[2]) + c * (p[8] - p[2])));
            }
        }
    }
    const float high = *std::max_element(top.begin(), top.end());
    if (high == none)
        return false;
    // Diagonal steps are made a little cheaper, so the slope also holds between the directions of the grid.
    const float a = float(m_cell * tan_max / 1.0824), b = a * 1.41421356f;
    // Offsets from the highest point. An edge lies between two points of the grid, so the surface goes on one point past it.
    std::vector<float> q(top.size());
    for (int j = 0; j < m_ny; ++j)
        for (int i = 0; i < m_nx; ++i) {
            const float own = top[size_t(j) * m_nx + i];
            float       v   = own;
            for (int dj = -1; dj <= 1; ++dj)
                for (int di = -1; di <= 1; ++di) {
                    const int i2 = i + 2 * di, j2 = j + 2 * dj;
                    if ((di == 0 && dj == 0) || i2 < 0 || j2 < 0 || i2 >= m_nx || j2 >= m_ny)
                        continue;
                    const float t1 = top[size_t(j + dj) * m_nx + i + di], t2 = top[size_t(j2) * m_nx + i2], step = di && dj ? b : a;
                    if (t1 != none && t2 != none && std::abs(t1 - t2) <= 1.1f * step && (own == none || own < t1 - 2.f * step))
                        v = std::max(v, std::min(high, 2.f * t1 - t2));
                }
            q[size_t(j) * m_nx + i] = v == none ? float(-bend) : std::max(float(-bend), v - high);
        }
    // The upper envelope: a neighbour may only be lower by the allowed slope.
    auto at = [&](int i, int j) -> float & { return q[size_t(j) * m_nx + i]; };
    for (int round = 0; round < 2; ++round) {
        for (int j = 0; j < m_ny; ++j)
            for (int i = 0; i < m_nx; ++i) {
                float &v = at(i, j);
                if (i) v = std::max(v, at(i - 1, j) - a);
                if (j) v = std::max(v, at(i, j - 1) - a);
                if (i && j) v = std::max(v, at(i - 1, j - 1) - b);
                if (i + 1 < m_nx && j) v = std::max(v, at(i + 1, j - 1) - b);
            }
        for (int j = m_ny - 1; j >= 0; --j)
            for (int i = m_nx - 1; i >= 0; --i) {
                float &v = at(i, j);
                if (i + 1 < m_nx) v = std::max(v, at(i + 1, j) - a);
                if (j + 1 < m_ny) v = std::max(v, at(i, j + 1) - a);
                if (i + 1 < m_nx && j + 1 < m_ny) v = std::max(v, at(i + 1, j + 1) - b);
                if (i && j + 1 < m_ny) v = std::max(v, at(i - 1, j + 1) - b);
            }
    }
    m_grid = std::move(q);
    double steep = 0., deep = 0.;
    for (int j = 0; j < m_ny; ++j)
        for (int i = 0; i < m_nx; ++i) {
            const float *v = m_grid.data() + size_t(j) * m_nx + i;
            deep = std::max(deep, -double(v[0]));
            if (i + 1 < m_nx && j + 1 < m_ny)
                steep = std::max(steep, std::hypot(double(v[1] - v[0]), double(v[m_nx] - v[0])) / m_cell);
        }
    m_bend  = deep;
    m_angle = degrees(steep);
    return true;
}

// Which faces become smooth, and which flat faces would turn into steps?
void AxisField::score(const indexed_triangle_set &its)
{
    double all_top = 0., gained = 0., lost = 0.;
    for (const auto &face : its.indices) {
        std::array<std::array<double, 3>, 3> p;
        for (int k = 0; k < 3; ++k) {
            const auto &v = its.vertices[size_t(face[k])];
            p[k] = {double(v.x()), double(v.y()), double(v.z())};
        }
        const double ux = p[1][0] - p[0][0], uy = p[1][1] - p[0][1], uz = p[1][2] - p[0][2], vx = p[2][0] - p[0][0], vy = p[2][1] - p[0][1], vz = p[2][2] - p[0][2];
        const double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx, len = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (len < 1e-9 || std::abs(nz) < 0.6 * len || std::min({p[0][2], p[1][2], p[2][2]}) < 0.05)
            continue;
        const double gx = -nx / nz, gy = -ny / nz, slope = std::hypot(gx, gy);
        const int    n = std::clamp(int(std::ceil(std::sqrt(len / 2. / 4.))), 1, 60);
        const double part = len / 2. / (n * (n + 1) / 2.);
        for (int i = 0; i < n; ++i)
            for (int j = 0; i + j < n; ++j) {
                const double b = (i + 1. / 3.) / n, c = (j + 1. / 3.) / n, x = p[0][0] + b * ux + c * vx, y = p[0][1] + b * uy + c * vy, z = p[0][2] + b * uz + c * vz;
                const double e = std::max(0.2, m_cell * 0.5), L = flat(x, y, z), w = weight(L), s = stretch(x, y, L);
                const double qx = (offset(x + e, y) - offset(x - e, y)) / (2. * e), qy = (offset(x, y + e) - offset(x, y - e)) / (2. * e);
                const double after = std::hypot(gx - w * qx, gy - w * qy) / s;
                const bool   was_flat = slope < 0.004, is_flat = after < std::min(0.5 * slope, std::max(0.012, 0.12 * slope));
                if (nz > 0.)
                    all_top += part;
                if (was_flat) {
                    if (after > 0.012)
                        lost += part;
                } else if (is_flat && nz > 0.)
                    gained += part;
            }
    }
    m_gain = all_top > 0. ? gained / all_top : 0.;
    m_loss = all_top > 0. ? lost / all_top : 0.;
}

std::shared_ptr<const AxisField> AxisField::detect(const indexed_triangle_set &its, const AxisSettings &settings)
{
    auto out = std::make_shared<AxisField>();
    auto flat = [&out](const char *why) { out->m_shape = AxisShape::Flat; out->m_bend = out->m_angle = 0.; out->m_grid.clear(); out->m_reason = why; return out; };
    if (settings.mode == AxisSettings::Off)
        return flat("Axis printing is off.");
    if (its.indices.empty())
        return flat("There is no model.");

    double z0 = std::numeric_limits<double>::max(), z1 = -z0;
    out->m_x0 = out->m_y0 = z0; out->m_x1 = out->m_y1 = z1;
    for (const auto &v : its.vertices) {
        out->m_x0 = std::min(out->m_x0, double(v.x())); out->m_x1 = std::max(out->m_x1, double(v.x()));
        out->m_y0 = std::min(out->m_y0, double(v.y())); out->m_y1 = std::max(out->m_y1, double(v.y()));
        z0 = std::min(z0, double(v.z())); z1 = std::max(z1, double(v.z()));
    }
    const double w = out->m_x1 - out->m_x0, h = out->m_y1 - out->m_y0;
    out->m_height = z1;
    if (w < 5. || h < 5.)
        return flat("The model is too narrow for curved layers.");

    const bool   follow  = settings.mode == AxisSettings::Auto || settings.mode == AxisSettings::FollowTop;
    const double tan_max = std::tan(std::clamp(settings.max_angle, 1., MAX_ANGLE) * GEO_PI / 180.);
    double       bend    = std::clamp(settings.bend, 0.1, follow ? MAX_BEND : MAX_WAVE);
    const double thick   = std::clamp(settings.thickness, 0.05, MAX_THICKNESS);
    const double bottom  = std::max(FLAT_BOTTOM, settings.start);
    out->m_step = std::clamp(settings.step, 0.2, 5.);
    out->m_from = bottom;

    if (follow) {
        // The last millimetre and a half has the full shape, so all top layers run in parallel.
        const double shell = 1.6, room = z1 - bottom - shell;
        bend = std::min(bend, thick * room / 1.5);
        if (bend < 0.2)
            return flat(settings.start > FLAT_BOTTOM ? "There is too little room above the start height for curved layers." : "The model is too low for curved layers.");
        if (!out->build_top(its, bend, tan_max) || out->m_bend < 0.1)
            return flat("The top is flat, so flat layers are best here.");
        out->m_shape = AxisShape::FollowTop;
        // Bend as late as possible: the lower part prints as usual.
        out->m_span = std::min(room, 1.5 * out->m_bend / thick);
        out->m_from = z1 - shell - out->m_span;
        out->m_to   = z1;
        out->score(its);
        // Bending costs time and changes the whole top, so Auto wants more than a rounded edge.
        if (out->m_gain < (settings.mode == AxisSettings::Auto ? 0.1 : 0.02))
            return flat("The top is too steep or too flat to gain anything, so flat layers are best here.");
        if (settings.mode == AxisSettings::Auto && out->m_loss > 0.5 * out->m_gain)
            return flat("Curved layers would put steps in other flat faces of this model, so flat layers are best here.");
        out->m_reason = "Curved layers follow the top.";
        return out;
    }

    out->m_cx = (out->m_x0 + out->m_x1) / 2.; out->m_cy = (out->m_y0 + out->m_y1) / 2.;
    const double a = settings.direction * GEO_PI / 180.;
    out->m_ca = std::cos(a); out->m_sa = std::sin(a);
    out->m_half   = std::max(2.5, (w * std::abs(out->m_ca) + h * std::abs(out->m_sa)) / 2.);
    out->m_radius = std::max(2.5, std::hypot(w, h) / 2.);
    out->m_k      = (settings.waves > 0 ? double(settings.waves) : std::max(1., std::round(out->m_half / 22.))) * GEO_PI / out->m_half;
    double steep; // slope for each millimetre of bend
    if (settings.mode == AxisSettings::Waves) { out->m_shape = AxisShape::Waves; steep = out->m_k; }
    else if (settings.mode == AxisSettings::Dome) { out->m_shape = AxisShape::Dome; steep = 4. / out->m_radius; }
    else { out->m_shape = AxisShape::Tilt; steep = 1. / out->m_half; }
    const double top = settings.end > 0. ? std::min(settings.end, z1) : z1;
    out->m_to   = top - FLAT_BOTTOM;
    if (out->m_to - out->m_from < 1.)
        return flat("There is too little room between the start and the end height for curved layers.");
    out->m_span = std::max(0.1, (out->m_to - out->m_from) * 0.45);
    out->m_bend = std::min({bend, tan_max / steep, thick * out->m_span / 1.5});
    if (out->m_bend < 0.15)
        return flat("The model is too low or too narrow for curved layers.");
    out->m_angle = degrees(out->m_bend * steep);
    out->score(its);
    out->m_reason = out->m_loss > 0.05 ? "Curved layers inside. Some flat faces inside the model may get small steps." : "Curved layers inside. The bottom and the top stay flat.";
    return out;
}

indexed_triangle_set AxisField::flatten(const indexed_triangle_set &its) const
{
    indexed_triangle_set out = its;
    if (!active())
        return out;
    const double limit = m_shape == AxisShape::FollowTop ? std::max(1.2, m_cell * 1.5) : 2., limit2 = limit * limit;
    for (int round = 0; round < 16; ++round) {
        std::unordered_map<uint64_t, int> mid;
        // An edge is split or not by its own length and height only, so both of its triangles agree.
        auto split = [&](int a, int b) -> int {
            const auto va = out.vertices[size_t(a)], vb = out.vertices[size_t(b)];
            const double dx = double(vb.x()) - va.x(), dy = double(vb.y()) - va.y(), dz = double(vb.z()) - va.z();
            if (std::max(va.z(), vb.z()) <= m_from - bend() || dx * dx + dy * dy + dz * dz <= limit2)
                return -1;
            const uint64_t key = (uint64_t(uint32_t(std::min(a, b))) << 32) | uint32_t(std::max(a, b));
            const auto     it  = mid.find(key);
            if (it != mid.end())
                return it->second;
            const int id = int(out.vertices.size());
            out.vertices.emplace_back((va + vb) * 0.5f);
            mid.emplace(key, id);
            return id;
        };
        std::vector<stl_triangle_vertex_indices> faces;
        faces.reserve(out.indices.size() * 2);
        for (size_t f = 0; f < out.indices.size(); ++f) {
            const int a = out.indices[f][0], b = out.indices[f][1], c = out.indices[f][2];
            const int ab = split(a, b), bc = split(b, c), ca = split(c, a);
            auto add = [&faces](int i, int j, int k) { faces.emplace_back(i, j, k); };
            const int count = (ab >= 0) + (bc >= 0) + (ca >= 0);
            if (count == 0) add(a, b, c);
            else if (count == 3) { add(a, ab, ca); add(ab, b, bc); add(ca, bc, c); add(ab, bc, ca); }
            else if (count == 1) {
                if (ab >= 0) { add(a, ab, c); add(ab, b, c); }
                else if (bc >= 0) { add(a, b, bc); add(a, bc, c); }
                else { add(a, b, ca); add(ca, b, c); }
            } else {
                if (ab < 0) { add(ca, bc, c); add(a, b, bc); add(a, bc, ca); }
                else if (bc < 0) { add(a, ab, ca); add(ab, b, c); add(ab, c, ca); }
                else { add(ab, b, bc); add(a, ab, bc); add(a, bc, c); }
            }
        }
        out.indices = std::move(faces);
        if (mid.empty() || out.indices.size() > 6000000)
            break;
    }
    for (auto &v : out.vertices)
        v.z() = float(flat(v.x(), v.y(), v.z()));
    return out;
}

// ---------- G-code ----------

AxisGCode::AxisGCode(std::shared_ptr<const AxisField> field, double shift_x, double shift_y, double max_z_speed, bool relative_e)
    : m_field(std::move(field)), m_sx(shift_x), m_sy(shift_y), m_max_z_speed(std::max(1., max_z_speed)), m_relative_e(relative_e)
{}

std::string AxisGCode::process(const std::string &gcode)
{
    if (!m_field || !m_field->active())
        return gcode;
    std::string out;
    out.reserve(gcode.size() * 2);
    const char *p = gcode.data(), *end = p + gcode.size();
    while (p < end) {
        const char *e = static_cast<const char *>(std::memchr(p, '\n', size_t(end - p)));
        if (e == nullptr) {
            line(p, end, out);
            break;
        }
        line(p, e, out);
        out += '\n';
        p = e + 1;
    }
    return out;
}

static bool starts(const char *b, const char *e, const char *word)
{
    const size_t n = std::strlen(word);
    return size_t(e - b) >= n && std::memcmp(b, word, n) == 0;
}

// The same, but G9 is not the start of G90.
static bool code(const char *b, const char *e, const char *word)
{
    const char *next = b + std::strlen(word);
    return starts(b, e, word) && (next == e || !(std::isdigit(static_cast<unsigned char>(*next)) || *next == '.'));
}

// Plain decimals only. The C functions follow the language of the computer, and read "1E5" as one number.
static bool read_number(const char *&p, const char *end, double &value)
{
    const char *c = p;
    const bool  minus = c < end && *c == '-';
    if (c < end && (*c == '-' || *c == '+'))
        ++c;
    double v = 0., unit = 1.;
    bool   any = false, point = false;
    for (; c < end; ++c) {
        if (*c >= '0' && *c <= '9') {
            any = true;
            v   = v * 10. + (*c - '0');
            if (point)
                unit *= 10.;
        } else if (*c == '.' && !point)
            point = true;
        else
            break;
    }
    if (!any)
        return false;
    value = (minus ? -v : v) / unit;
    p     = c;
    return true;
}

static void write_number(std::string &out, double value, int digits)
{
    long long unit = 1;
    for (int i = 0; i < digits; ++i)
        unit *= 10;
    const long long all = std::llround(value * double(unit)), size = std::abs(all);
    if (all < 0)
        out += '-';
    out += std::to_string(size / unit);
    if (digits > 0) {
        const std::string part = std::to_string(size % unit);
        out += '.';
        out.append(size_t(digits) - part.size(), '0');
        out += part;
    }
}

static void write_axis(std::string &out, char axis, double value, int digits)
{
    out += ' ';
    out += axis;
    write_number(out, value, digits);
}

// The screws of the Z axis are slow. Slow the whole move down, so they can keep up.
void AxisGCode::speed(double f, double run, double dz, std::string &out)
{
    if (f <= 0.)
        return;
    if (std::abs(dz) > 1e-6)
        f = std::min(f, std::max(60., m_max_z_speed * 60. * std::sqrt(run * run + dz * dz) / std::abs(dz)));
    // The slicer's own speed is kept exactly. Below it, 5 % of room spares a new speed on every short move.
    const bool full = f >= m_f - 0.5;
    if (f < m_sent_f - 0.5 || f > (full ? m_sent_f + 0.5 : 1.1 * m_sent_f)) {
        f = std::max(1., std::floor((full ? f : 0.95 * f) + 1e-6));
        write_axis(out, 'F', f, 0);
        m_sent_f = f;
    }
}

// k: how much thicker the layer is here.
void AxisGCode::segment(double x, double y, double L, double e, bool has_e, double k, std::string &out)
{
    const double z = m_field->z(x - m_sx, y - m_sy, L), dz = z - m_real, run = std::hypot(x - m_x, y - m_y);
    out += "G1";
    write_axis(out, 'X', x, 3);
    write_axis(out, 'Y', y, 3);
    write_axis(out, 'Z', z, 3);
    if (has_e) {
        // What the rounding leaves over goes into the next piece.
        const double want = e * k + m_e_rest, sent = std::round(want * 1e5) / 1e5;
        m_e_rest = want - sent;
        m_e_out += sent;
        write_axis(out, 'E', m_relative_e ? sent : m_e_out, 5);
    }
    // A thicker layer takes more plastic, so move slower: the hotend melts no more than the slicer planned.
    speed(m_f / std::max(1., k), run, dz, out);
    if (has_e && e > 0.) {
        m_printed = std::max(m_printed, L);
        if (run > 0.05)
            m_steepest = std::max(m_steepest, degrees(std::abs(dz) / run));
    }
    m_x = x; m_y = y; m_L = L; m_real = z;
}

// Straight up or down, without touching X and Y.
void AxisGCode::lift(double z, std::string &out)
{
    if (std::abs(z - m_real) < 5e-4)
        return;
    out += "G1";
    write_axis(out, 'Z', z, 3);
    speed(m_f > 0. ? m_f : m_max_z_speed * 60., 0., z - m_real, out);
    out += '\n';
    m_real = z;
}

// The way from an unknown place: up above all that is printed, straight over, and the caller goes down.
void AxisGCode::go_back(double x, double y, double L, std::string &out)
{
    lift(std::max({m_real, m_field->clear(m_printed), m_field->clear(L), m_field->z(x - m_sx, y - m_sy, L)}), out);
    out += "G1";
    write_axis(out, 'X', x, 3);
    write_axis(out, 'Y', y, 3);
    speed(m_f, 1., 0., out);
    out += '\n';
    m_x = x; m_y = y; m_L = L;
    m_known_xy = true;
    m_lost     = false;
}

void AxisGCode::line(const char *b, const char *end, std::string &out)
{
    const char *raw_begin = b;
    auto        raw       = [&]() { out.append(raw_begin, end); };
    while (b < end && (*b == ' ' || *b == '\t'))
        ++b;
    if (b < end && *b == ';') {
        if (starts(b, end, "; SKIPPABLE_START")) ++m_raw;
        else if (starts(b, end, "; SKIPPABLE_END")) m_raw = std::max(0, m_raw - 1);
        else if (starts(b, end, "; LAYER_HEIGHT:")) {
            const char *p = b + 15;
            double      height;
            while (p < end && *p == ' ')
                ++p;
            if (read_number(p, end, height))
                m_height = std::clamp(height, 0.02, 2.);
        }
        return raw();
    }
    // The printer's own codes for a new filament stay as they are.
    if (starts(b, end, "M620 S")) ++m_raw;
    if (m_raw > 0 && b < end && *b != '\r' && !m_lost && m_known_xy && m_known_z) {
        // These codes may move the head anywhere at its present height, so it has to be above everything first.
        const double f = m_f;
        lift(std::max({m_real, m_field->clear(m_printed), m_field->clear(m_L)}), out);
        if (f > 0. && m_sent_f != f) {
            out += "G1";
            write_axis(out, 'F', f, 0);
            out += '\n';
            m_sent_f = f;
        }
        m_lost = true;
    }
    if (starts(b, end, "M621 S")) { m_raw = std::max(0, m_raw - 1); return raw(); }
    if (code(b, end, "G90")) { m_relative_xyz = false; return raw(); }
    if (code(b, end, "G91")) { m_relative_xyz = true; return raw(); }
    if (code(b, end, "M83")) { m_relative_e = true; return raw(); }
    if (code(b, end, "M82")) { m_relative_e = false; return raw(); }

    const bool g92 = starts(b, end, "G92 ");
    int        g   = -1;
    if (end - b > 2 && b[0] == 'G' && b[1] >= '0' && b[1] <= '3' && !std::isdigit(static_cast<unsigned char>(b[2])) && b[2] != '.')
        g = b[1] - '0';
    if (g < 0 && !g92)
        return raw();

    double v[26] = {};
    bool   has[26] = {};
    const char *comment = std::find(b, end, ';');
    for (const char *p = b + 2; p < comment;) {
        const char letter = *p++;
        if (letter >= 'A' && letter <= 'Z')
            has[letter - 'A'] = read_number(p, comment, v[letter - 'A']);
    }
    enum { E = 'E' - 'A', F = 'F' - 'A', I = 'I' - 'A', J = 'J' - 'A', P = 'P' - 'A', X = 'X' - 'A', Y = 'Y' - 'A', Z = 'Z' - 'A' };
    if (g92) {
        if (has[E]) { m_e = v[E]; m_e_out = v[E]; }
        return raw();
    }
    if (has[F])
        m_f = v[F];
    double de = 0.;
    if (has[E]) {
        de = m_relative_e ? v[E] : v[E] - m_e;
        m_e = m_relative_e ? m_e + v[E] : v[E];
    }
    const double x = has[X] ? (m_relative_xyz ? m_x + v[X] : v[X]) : m_x, y = has[Y] ? (m_relative_xyz ? m_y + v[Y] : v[Y]) : m_y, L = has[Z] ? (m_relative_xyz ? m_L + v[Z] : v[Z]) : m_L;
    const bool   arc   = g >= 2 && (has[I] || has[J]);
    const bool   moves = has[X] || has[Y] || has[Z] || arc;
    const bool   known = (m_known_xy || (has[X] && has[Y])) && (m_known_z || has[Z]);
    // Without a full target nobody can tell where a lost head goes, so only its height counts.
    const bool   astray = m_lost && !(has[X] && has[Y]) && de <= 0.;

    if (astray && m_raw == 0 && !m_relative_xyz && !arc && has[Z] && !has[X] && !has[Y] && !has[E]) {
        std::string text;
        lift(std::max(m_field->clear(L), m_field->clear(m_printed)), text);
        out.append(text, 0, text.empty() ? 0 : text.size() - 1); // the caller ends the line
        if (comment < end) {
            if (!text.empty())
                out += ' ';
            out.append(comment, end);
        }
        m_L = L;
        return;
    }
    if (m_raw > 0 || m_relative_xyz || !moves || !known || astray) {
        // Lift the printer's own moves over anything that stands above the flat height.
        const bool high = has[Z] && !m_relative_xyz && (m_raw > 0 || m_lost);
        double     real = m_real;
        if (has[Z])
            real = m_relative_xyz ? m_real + v[Z] : m_raw > 0 ? m_field->clear(L) : m_lost ? std::max(m_field->clear(L), m_field->clear(m_printed)) : L;
        const std::string before = std::exchange(out, std::string());
        raw();
        auto put = [&](char axis, double value, int digits) {
            const size_t at = out.find(axis);
            size_t       to = at + 1;
            while (to < out.size() && (std::isdigit(static_cast<unsigned char>(out[to])) || std::strchr(".-+", out[to])))
                ++to;
            std::string text;
            write_number(text, value, digits);
            out.replace(at + 1, to - at - 1, text);
        };
        if (high && real != L)
            put('Z', real, 3);
        if (has[E]) {
            m_e_out += de;
            if (!m_relative_e)
                put('E', m_e_out, 5);
        }
        out.insert(0, before);
        if (has[F]) m_sent_f = v[F];
        m_known_xy = m_known_xy || (has[X] && has[Y]);
        m_known_z  = m_known_z || has[Z];
        m_x = x; m_y = y; m_L = L; m_real = real;
        return;
    }
    if (!m_known_xy || !m_known_z) { // the first real position
        m_known_xy = m_known_z = true;
        if (has[X] || has[Y]) { m_x = x; m_y = y; }
        m_L = L; m_real = m_field->z(m_x - m_sx, m_y - m_sy, m_L);
    }
    if (m_lost) {
        if (de > 0.) { // the line starts where the slicer left the head
            go_back(m_x, m_y, m_L, out);
            lift(m_field->z(m_x - m_sx, m_y - m_sy, m_L), out);
        } else
            go_back(x, y, L, out);
    }

    // Turn arcs into short lines.
    double total = std::hypot(x - m_x, y - m_y), radius = 0., from = 0., sweep = 0., cx = 0., cy = 0.;
    if (arc) {
        cx = m_x + v[I]; cy = m_y + v[J];
        radius = std::hypot(m_x - cx, m_y - cy);
        from   = std::atan2(m_y - cy, m_x - cx);
        sweep  = std::atan2(y - cy, x - cx) - from;
        if (g == 2) { while (sweep >= -1e-9) sweep -= 2. * GEO_PI; } else { while (sweep <= 1e-9) sweep += 2. * GEO_PI; }
        if (total > 1e-4 && std::abs(std::abs(sweep) - 2. * GEO_PI) < 1e-6)
            sweep = 0.;
        if (has[P] && v[P] > 1.) // more than one turn
            sweep += (g == 2 ? -2. : 2.) * GEO_PI * (std::min(v[P], 100.) - 1.);
        total = std::abs(sweep) * radius;
    }
    // The layer on top of a bent one can be flat itself, but its thickness still changes along the way.
    const bool curved = m_field->bends(L) || m_field->bends(m_L) || (de > 0. && m_field->bends(L - m_height));
    int        n      = curved ? std::max(1, int(std::ceil(total / m_field->step()))) : 1;
    if (arc)
        n = std::max(n, int(std::ceil(std::abs(sweep) / (2. * std::acos(1. - std::min(0.5, 0.01 / std::max(radius, 0.05)))))));
    n = std::min(n, 5000);
    const double x0 = m_x, y0 = m_y, L0 = m_L;
    auto point = [&](double t, double &px, double &py, double &pL) {
        px = t >= 1. ? x : arc ? cx + radius * std::cos(from + sweep * t) : x0 + (x - x0) * t;
        py = t >= 1. ? y : arc ? cy + radius * std::sin(from + sweep * t) : y0 + (y - y0) * t;
        pL = t >= 1. ? L : L0 + (L - L0) * t;
    };
    double t0 = 0.;
    for (int i = 1; i <= n; ++i) {
        const double t1 = double(i) / n;
        while (t0 < t1) {
            double t = t1, px, py, pL, mx, my, mL;
            point(t, px, py, pL);
            point((t0 + t) / 2., mx, my, mL);
            // A sharp crest between two points would be cut off, so go there in smaller steps.
            for (int half = 0; curved && total > 1e-4 && half < 3 && std::abs(m_field->z(mx - m_sx, my - m_sy, mL) - (m_real + m_field->z(px - m_sx, py - m_sy, pL)) / 2.) > 0.02; ++half) {
                t = (t0 + t) / 2.;
                point(t, px, py, pL);
                point((t0 + t) / 2., mx, my, mL);
            }
            // Thicker or thinner layers need more or less plastic. Retractions keep their length.
            const double k = has[E] && de > 0. && total > 1e-4 ? m_field->stretch(mx - m_sx, my - m_sy, mL - m_height / 2.) : 1.;
            if (t0 > 0.)
                out += '\n';
            segment(px, py, pL, de * (t - t0), has[E], k, out);
            t0 = t;
        }
    }
    if (comment < end) {
        out += ' ';
        out.append(comment, end);
    }
}

} // namespace Slic3r
