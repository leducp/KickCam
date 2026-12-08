#include "kickcam/processing/ColorChecker.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "kickcam/processing/Format.h"

namespace kickcam::processing
{
    namespace
    {
        constexpr std::size_t COLUMNS = 6;
        constexpr std::size_t ROWS = 4;
        constexpr std::size_t FIRST_GREY = 18;
        constexpr double SAMPLE_SHARE = 0.25; // of the pitch, the half-width of a patch's box
        constexpr std::array<std::size_t, 4> CORNER_PATCHES{0, COLUMNS - 1, PATCHES - 1, PATCHES - COLUMNS};

        using Rgb = std::array<double, 3>;
        using Matrix = std::array<double, 9>;

        double decode(double code, Curve curve)
        {
            double const unit = code / 255.0;
            if (curve == Curve::linear)
            {
                return unit;
            }
            if (unit <= 0.04045)
            {
                return unit / 12.92;
            }
            return std::pow((unit + 0.055) / 1.055, 2.4);
        }

        Rgb reference(std::size_t patch)
        {
            Rgb linear;
            for (std::size_t c = 0; c < 3; ++c)
            {
                linear[c] = decode(CHECKER_SRGB[patch][c], Curve::srgb);
            }
            return linear;
        }

        // Linear sRGB with a D65 white.
        Rgb lab(Rgb const& linear)
        {
            constexpr Matrix TO_XYZ{0.4124, 0.3576, 0.1805, 0.2126, 0.7152, 0.0722, 0.0193, 0.1192, 0.9505};
            constexpr Rgb WHITE{0.95047, 1.0, 1.08883};
            constexpr double EDGE = 6.0 / 29.0;
            Rgb f;
            for (std::size_t i = 0; i < 3; ++i)
            {
                double t = 0.0;
                for (std::size_t j = 0; j < 3; ++j)
                {
                    t += TO_XYZ[3 * i + j] * std::clamp(linear[j], 0.0, 1.0);
                }
                t /= WHITE[i];
                f[i] = t / (3.0 * EDGE * EDGE) + 4.0 / 29.0;
                if (t > EDGE * EDGE * EDGE)
                {
                    f[i] = std::cbrt(t);
                }
            }
            return {116.0 * f[1] - 16.0, 500.0 * (f[0] - f[1]), 200.0 * (f[1] - f[2])};
        }

        double delta_e(Rgb const& linear, Rgb const& expected)
        {
            Rgb const a = lab(linear);
            Rgb const b = lab(expected);
            return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
        }

        Matrix inverse(Matrix const& m)
        {
            Matrix cofactors{m[4] * m[8] - m[5] * m[7], m[2] * m[7] - m[1] * m[8], m[1] * m[5] - m[2] * m[4],
                             m[5] * m[6] - m[3] * m[8], m[0] * m[8] - m[2] * m[6], m[2] * m[3] - m[0] * m[5],
                             m[3] * m[7] - m[4] * m[6], m[1] * m[6] - m[0] * m[7], m[0] * m[4] - m[1] * m[3]};
            double const determinant = m[0] * cofactors[0] + m[1] * cofactors[3] + m[2] * cofactors[6];
            for (double& c : cofactors)
            {
                c /= determinant;
            }
            return cofactors;
        }

        Rgb times(Matrix const& m, Rgb const& v)
        {
            Rgb out{};
            for (std::size_t i = 0; i < 3; ++i)
            {
                for (std::size_t j = 0; j < 3; ++j)
                {
                    out[i] += m[3 * i + j] * v[j];
                }
            }
            return out;
        }

        constexpr int TOLERANCE = 24; // codes, on each channel, from a region's seed
        constexpr std::size_t MIN_AREA = 16; // pixels

        struct Region
        {
            Point centre;
            double area;
        };

        // Square-looking regions of pixels close to their seed: comparing to the seed rather than to the neighbour
        // keeps a region from creeping along a blurred edge.
        std::vector<Region> squares(Frame const& frame)
        {
            std::size_t const width = frame.width;
            std::size_t const height = frame.height;
            std::size_t const stride = width * 3 + frame.padding_x;
            auto const pixel = [&](std::size_t i) { return frame.buffer.data() + i / width * stride + i % width * 3; };
            auto const close = [&](std::size_t i, std::size_t j)
            {
                uint8_t const* a = pixel(i);
                uint8_t const* b = pixel(j);
                return std::abs(a[0] - b[0]) <= TOLERANCE and std::abs(a[1] - b[1]) <= TOLERANCE
                       and std::abs(a[2] - b[2]) <= TOLERANCE;
            };

            std::vector<Region> found;
            std::vector<bool> seen(width * height);
            std::vector<std::size_t> pending;
            for (std::size_t seed = 0; seed < seen.size(); ++seed)
            {
                if (seen[seed])
                {
                    continue;
                }
                seen[seed] = true;
                pending.push_back(seed);
                double sum_x = 0.0;
                double sum_y = 0.0;
                std::size_t area = 0;
                std::size_t left = width;
                std::size_t right = 0;
                std::size_t top = height;
                std::size_t bottom = 0;
                while (not pending.empty())
                {
                    std::size_t const i = pending.back();
                    pending.pop_back();
                    std::size_t const x = i % width;
                    std::size_t const y = i / width;
                    sum_x += static_cast<double>(x);
                    sum_y += static_cast<double>(y);
                    ++area;
                    left = std::min(left, x);
                    right = std::max(right, x);
                    top = std::min(top, y);
                    bottom = std::max(bottom, y);
                    auto const visit = [&](std::size_t j)
                    {
                        if (not seen[j] and close(seed, j))
                        {
                            seen[j] = true;
                            pending.push_back(j);
                        }
                    };
                    if (x > 0)
                    {
                        visit(i - 1);
                    }
                    if (x + 1 < width)
                    {
                        visit(i + 1);
                    }
                    if (y > 0)
                    {
                        visit(i - width);
                    }
                    if (y + 1 < height)
                    {
                        visit(i + width);
                    }
                }
                std::size_t const box_width = right - left + 1;
                std::size_t const box_height = bottom - top + 1;
                // A square turned by 45 degrees fills half its bounding box.
                bool const square = box_width <= 2 * box_height and box_height <= 2 * box_width
                                    and 2 * area >= box_width * box_height;
                if (square and area >= MIN_AREA and area * PATCHES <= seen.size())
                {
                    double const count = static_cast<double>(area);
                    found.push_back({{sum_x / count, sum_y / count}, count});
                }
            }
            return found;
        }

        // Regions of about one size close enough to be lattice neighbours.
        bool neighbours(Region const& a, Region const& b)
        {
            double const larger = std::max(a.area, b.area);
            double const distance = std::hypot(a.centre.x - b.centre.x, a.centre.y - b.centre.y);
            return larger < 1.5 * std::min(a.area, b.area) and distance < 2.0 * std::sqrt(larger);
        }

        // The largest cluster of neighbouring regions.
        std::vector<Point> cluster(std::vector<Region> const& regions)
        {
            std::vector<Point> best;
            std::vector<bool> taken(regions.size());
            for (std::size_t seed = 0; seed < regions.size(); ++seed)
            {
                if (taken[seed])
                {
                    continue;
                }
                std::vector<std::size_t> members{seed};
                taken[seed] = true;
                for (std::size_t k = 0; k < members.size(); ++k)
                {
                    for (std::size_t j = 0; j < regions.size(); ++j)
                    {
                        if (not taken[j] and neighbours(regions[members[k]], regions[j]))
                        {
                            taken[j] = true;
                            members.push_back(j);
                        }
                    }
                }
                if (members.size() > best.size())
                {
                    best.clear();
                    for (std::size_t member : members)
                    {
                        best.push_back(regions[member].centre);
                    }
                }
            }
            return best;
        }

        double median(std::vector<double> values)
        {
            std::ranges::nth_element(values, values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2));
            return values[values.size() / 2];
        }

        struct Lattice
        {
            Point origin;
            Point u; // one column along
            Point v; // one row along
        };

        // The lattice steps from the vectors between neighbours, the one closer to horizontal as u.
        result<Lattice> steps(std::vector<Point> const& centres)
        {
            std::vector<double> nearest;
            for (Point const& p : centres)
            {
                double closest = std::numeric_limits<double>::infinity();
                for (Point const& q : centres)
                {
                    double const distance = std::hypot(q.x - p.x, q.y - p.y);
                    if (distance > 0.0)
                    {
                        closest = std::min(closest, distance);
                    }
                }
                nearest.push_back(closest);
            }
            double const pitch = median(nearest);

            std::array<std::vector<double>, 4> parts; // u.x, u.y, v.x, v.y
            for (Point const& p : centres)
            {
                for (Point const& q : centres)
                {
                    double dx = q.x - p.x;
                    double dy = q.y - p.y;
                    double const distance = std::hypot(dx, dy);
                    if (distance < 0.75 * pitch or distance > 1.33 * pitch)
                    {
                        continue;
                    }
                    std::size_t first = 0;
                    double along = dx;
                    if (std::abs(dy) > std::abs(dx))
                    {
                        first = 2;
                        along = dy;
                    }
                    if (along < 0.0)
                    {
                        dx = -dx;
                        dy = -dy;
                    }
                    parts[first].push_back(dx);
                    parts[first + 1].push_back(dy);
                }
            }
            if (parts[0].empty() or parts[2].empty())
            {
                return make_unexpected(Errc::not_available);
            }
            return Lattice{centres.front(), {median(parts[0]), median(parts[1])}, {median(parts[2]), median(parts[3])}};
        }

        struct Cell
        {
            long a;
            long b;
            Point centre;
        };

        std::vector<Cell> cells(Lattice const& lattice, std::vector<Point> const& centres)
        {
            double const determinant = lattice.u.x * lattice.v.y - lattice.u.y * lattice.v.x;
            std::vector<Cell> found;
            for (Point const& p : centres)
            {
                double const dx = p.x - lattice.origin.x;
                double const dy = p.y - lattice.origin.y;
                double const a = (dx * lattice.v.y - dy * lattice.v.x) / determinant;
                double const b = (lattice.u.x * dy - lattice.u.y * dx) / determinant;
                found.push_back({std::lround(a), std::lround(b), p});
            }
            return found;
        }

        // Gaussian elimination with partial pivoting.
        std::array<double, 4> solve(std::array<double, 16> m, std::array<double, 4> r)
        {
            for (std::size_t col = 0; col < 4; ++col)
            {
                std::size_t pivot = col;
                for (std::size_t row = col + 1; row < 4; ++row)
                {
                    if (std::abs(m[4 * row + col]) > std::abs(m[4 * pivot + col]))
                    {
                        pivot = row;
                    }
                }
                for (std::size_t k = 0; k < 4; ++k)
                {
                    std::swap(m[4 * col + k], m[4 * pivot + k]);
                }
                std::swap(r[col], r[pivot]);
                for (std::size_t row = col + 1; row < 4; ++row)
                {
                    double const factor = m[4 * row + col] / m[4 * col + col];
                    for (std::size_t k = col; k < 4; ++k)
                    {
                        m[4 * row + k] -= factor * m[4 * col + k];
                    }
                    r[row] -= factor * r[col];
                }
            }
            std::array<double, 4> x{};
            for (std::size_t row = 4; row-- > 0;)
            {
                double sum = r[row];
                for (std::size_t k = row + 1; k < 4; ++k)
                {
                    sum -= m[4 * row + k] * x[k];
                }
                x[row] = sum / m[4 * row + row];
            }
            return x;
        }

        // Least squares of the cells' centres on the bilinear interpolation patch_centres() makes, which follows a
        // slight perspective and places a corner patch that went undetected.
        Corners fit_corners(std::vector<Cell> const& found, long first_a, long first_b, long columns, long rows)
        {
            std::array<double, 16> gram{};
            std::array<double, 4> x{};
            std::array<double, 4> y{};
            for (Cell const& cell : found)
            {
                double const u = static_cast<double>(cell.a - first_a) / static_cast<double>(columns - 1);
                double const v = static_cast<double>(cell.b - first_b) / static_cast<double>(rows - 1);
                std::array<double, 4> const w{(1.0 - u) * (1.0 - v), u * (1.0 - v), u * v, (1.0 - u) * v};
                for (std::size_t i = 0; i < 4; ++i)
                {
                    for (std::size_t j = 0; j < 4; ++j)
                    {
                        gram[4 * i + j] += w[i] * w[j];
                    }
                    x[i] += w[i] * cell.centre.x;
                    y[i] += w[i] * cell.centre.y;
                }
            }
            std::array<double, 4> const cx = solve(gram, x);
            std::array<double, 4> const cy = solve(gram, y);
            return {Point{cx[0], cy[0]}, Point{cx[1], cy[1]}, Point{cx[2], cy[2]}, Point{cx[3], cy[3]}};
        }
    }

    std::array<Point, PATCHES> patch_centres(Corners const& corners)
    {
        auto const [top_left, top_right, bottom_right, bottom_left] = corners;
        std::array<Point, PATCHES> centres;
        for (std::size_t row = 0; row < ROWS; ++row)
        {
            double const v = static_cast<double>(row) / (ROWS - 1);
            for (std::size_t column = 0; column < COLUMNS; ++column)
            {
                double const u = static_cast<double>(column) / (COLUMNS - 1);
                double const a = (1.0 - u) * (1.0 - v);
                double const b = u * (1.0 - v);
                double const c = u * v;
                double const d = (1.0 - u) * v;
                centres[row * COLUMNS + column] = {
                    a * top_left.x + b * top_right.x + c * bottom_right.x + d * bottom_left.x,
                    a * top_left.y + b * top_right.y + c * bottom_right.y + d * bottom_left.y};
            }
        }
        return centres;
    }

    result<void> measure(Frame const& frame, Corners const& corners, Patches& patches)
    {
        auto format = image_format(frame);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        if (format->layout != Layout::rgb and format->layout != Layout::bgr)
        {
            return make_unexpected(Errc::not_implemented);
        }
        std::array<std::size_t, 3> order{0, 1, 2};
        if (format->layout == Layout::bgr)
        {
            order = {2, 1, 0};
        }

        double const pitch = std::hypot(corners[1].x - corners[0].x, corners[1].y - corners[0].y) / (COLUMNS - 1);
        int64_t const half = std::max(int64_t{1}, static_cast<int64_t>(SAMPLE_SHARE * pitch));
        std::array<Point, PATCHES> const centres = patch_centres(corners);
        for (Point const& centre : centres)
        {
            int64_t const x = std::llround(centre.x);
            int64_t const y = std::llround(centre.y);
            if (x - half < 0 or y - half < 0 or x + half >= int64_t{frame.width} or y + half >= int64_t{frame.height})
            {
                return make_unexpected(Errc::out_of_range);
            }
        }

        std::size_t const stride = std::size_t{frame.width} * 3 + frame.padding_x;
        for (std::size_t patch = 0; patch < PATCHES; ++patch)
        {
            std::size_t const left = static_cast<std::size_t>(std::llround(centres[patch].x) - half);
            std::size_t const top = static_cast<std::size_t>(std::llround(centres[patch].y) - half);
            std::size_t const side = static_cast<std::size_t>(2 * half + 1);
            for (std::size_t y = top; y < top + side; ++y)
            {
                uint8_t const* pixel = frame.buffer.data() + y * stride + left * 3;
                for (std::size_t x = 0; x < side; ++x, pixel += 3)
                {
                    for (std::size_t c = 0; c < 3; ++c)
                    {
                        uint8_t const code = pixel[order[c]];
                        patches.sums[patch][c] += code;
                        if (code >= CLIPPED)
                        {
                            patches.clipped[patch] = true;
                        }
                    }
                }
            }
            patches.pixels[patch] += side * side;
        }
        return {};
    }

    result<ColorFit> fit(Patches const& patches, Settings const& settings)
    {
        if (settings.matrix != IDENTITY)
        {
            return make_unexpected(Errc::invalid_parameter);
        }

        ColorFit fitted{};
        std::array<Rgb, PATCHES> linear{};
        std::size_t used = 0;
        std::size_t greys = 0;
        Rgb ratios{};
        for (std::size_t patch = 0; patch < PATCHES; ++patch)
        {
            bool usable = patches.pixels[patch] > 0 and not patches.clipped[patch];
            for (std::size_t c = 0; c < 3 and usable; ++c)
            {
                double const mean = static_cast<double>(patches.sums[patch][c]) / static_cast<double>(patches.pixels[patch]);
                linear[patch][c] = decode(mean, settings.curve);
                usable = linear[patch][c] > 0.0;
            }
            fitted.used[patch] = usable;
            if (not usable)
            {
                continue;
            }
            ++used;
            if (patch >= FIRST_GREY)
            {
                ++greys;
                Rgb const expected = reference(patch);
                for (std::size_t c = 0; c < 3; ++c)
                {
                    ratios[c] += expected[c] / linear[patch][c];
                }
            }
        }
        if (greys < 2 or used < 12)
        {
            return make_unexpected(Errc::not_available);
        }

        Rgb balance;
        double exposure = 0.0;
        for (std::size_t c = 0; c < 3; ++c)
        {
            balance[c] = ratios[c] / ratios[1];
        }
        for (std::size_t patch = FIRST_GREY; patch < PATCHES; ++patch)
        {
            if (fitted.used[patch])
            {
                exposure += reference(patch)[1] / (linear[patch][1] * balance[1]);
            }
        }
        exposure /= static_cast<double>(greys);

        // Least squares of the balanced values against the references, one matrix row per output channel, each
        // constrained to sum to one: x = u - G^-1 1 (1.u - 1) / (1.G^-1 1), with u = G^-1 A^T t.
        Matrix gram{};
        Matrix cross{}; // A^T t, by output channel then input channel
        for (std::size_t patch = 0; patch < PATCHES; ++patch)
        {
            for (std::size_t c = 0; c < 3; ++c)
            {
                linear[patch][c] *= balance[c] * exposure;
            }
            if (not fitted.used[patch])
            {
                continue;
            }
            Rgb const expected = reference(patch);
            for (std::size_t i = 0; i < 3; ++i)
            {
                for (std::size_t j = 0; j < 3; ++j)
                {
                    gram[3 * i + j] += linear[patch][i] * linear[patch][j];
                    cross[3 * i + j] += expected[i] * linear[patch][j];
                }
            }
        }
        Matrix const g = inverse(gram);
        Rgb const ones = times(g, {1.0, 1.0, 1.0});
        double const norm = ones[0] + ones[1] + ones[2];
        Matrix matrix;
        for (std::size_t row = 0; row < 3; ++row)
        {
            Rgb const u = times(g, {cross[3 * row], cross[3 * row + 1], cross[3 * row + 2]});
            double const excess = (u[0] + u[1] + u[2] - 1.0) / norm;
            for (std::size_t c = 0; c < 3; ++c)
            {
                matrix[3 * row + c] = u[c] - ones[c] * excess;
            }
        }

        for (std::size_t i = 0; i < matrix.size(); ++i)
        {
            if (not (std::abs(matrix[i]) < MAX_COEFFICIENT))
            {
                return make_unexpected(Errc::out_of_range);
            }
            fitted.matrix[i] = static_cast<float>(matrix[i]);
        }
        for (std::size_t c = 0; c < 3; ++c)
        {
            double const gain = settings.gains[c] * balance[c];
            if (not (gain <= MAX_GAIN))
            {
                return make_unexpected(Errc::out_of_range);
            }
            fitted.gains[c] = static_cast<float>(gain);
        }

        for (std::size_t patch = 0; patch < PATCHES; ++patch)
        {
            if (not fitted.used[patch])
            {
                continue;
            }
            Rgb const expected = reference(patch);
            double const before = delta_e(linear[patch], expected);
            double const after = delta_e(times(matrix, linear[patch]), expected);
            fitted.before.mean += before / static_cast<double>(used);
            fitted.after.mean += after / static_cast<double>(used);
            fitted.before.max = std::max(fitted.before.max, before);
            fitted.after.max = std::max(fitted.after.max, after);
        }
        return fitted;
    }

    result<Corners> find_corners(Frame const& frame)
    {
        auto format = image_format(frame);
        if (not format)
        {
            return std::unexpected(format.error());
        }
        if (format->layout != Layout::rgb and format->layout != Layout::bgr)
        {
            return make_unexpected(Errc::not_implemented);
        }

        std::vector<Point> const centres = cluster(squares(frame));
        if (centres.size() < 12)
        {
            return make_unexpected(Errc::not_available);
        }
        auto lattice = steps(centres);
        if (not lattice)
        {
            return std::unexpected(lattice.error());
        }
        std::vector<Cell> const found = cells(*lattice, centres);

        auto const [first_a, last_a] = std::ranges::minmax(found, {}, &Cell::a);
        auto const [first_b, last_b] = std::ranges::minmax(found, {}, &Cell::b);
        long const columns = last_a.a - first_a.a + 1;
        long const rows = last_b.b - first_b.b + 1;
        bool const wide = columns == 6 and rows == 4;
        if (not wide and not (columns == 4 and rows == 6))
        {
            return make_unexpected(Errc::not_available);
        }

        // Clockwise on the image from the lattice's first cell. Measuring a tall lattice as wide misplaces the inner
        // patches only.
        Corners const ring = fit_corners(found, first_a.a, first_b.b, columns, rows);
        Patches patches;
        if (auto done = measure(frame, ring, patches); not done)
        {
            return std::unexpected(done.error());
        }
        std::array<uint64_t, 4> brightness{};
        for (std::size_t k = 0; k < ring.size(); ++k)
        {
            for (uint64_t sum : patches.sums[CORNER_PATCHES[k]])
            {
                brightness[k] += sum;
            }
        }

        std::size_t const white = static_cast<std::size_t>(std::ranges::max_element(brightness) - brightness.begin());
        // An upright or reversed chart has its white patch at an odd corner of a wide lattice.
        if ((white % 2 == 1) != wide)
        {
            return make_unexpected(Errc::not_available);
        }
        return Corners{ring[(white + 1) % 4], ring[(white + 2) % 4], ring[(white + 3) % 4], ring[white]};
    }
}
