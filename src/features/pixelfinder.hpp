#pragma once
// Pixel finder: the places around the player where the game's collision holds a pixel surf, found with the game's own hull traces and the
// DLL's copy of CS2's air movement (edgebug_sim.hpp), the same pair the edge bug's look-ahead uses.
//
// A spot is a pixel when a hull resting there, moving along the face at 250 u/s, ends two ticks in a row in the air with the fall cut to
// the slip window after running into something facing up. The scan:
//   faces    hull sweeps from the player's origin in 24 directions, 256 units, at the feet and 40 units over and under them: the first
//            face each meets (|normal z| < 0.7), one per plane
//   columns  every 8 units along a face, 64 each way: the hull flush with the face (a sweep into it), then
//              ledge  dropped from 72 units over the face's height: where it comes to rest (a ledge on the face, a crease with a slope, a
//                     floor) checked, pushed into the face and not
//              edge   when the hull fits over the face up there: dropped from over it (the face's top) and from flush (past it), the
//                     step between the two narrowed down (22 halvings) and the overlaps just past it checked: a pixel on an edge is a
//                     band a few thousandths wide there, if it is anywhere
// It runs a few hundred traces a tick until the area is done, again when the player has moved 96 units on.
#include "pixelsurf.hpp"
#include "edgebug_sim.hpp"

#include <vector>

namespace feat {

struct PixelSpot {
    sdk::Vec3 at{};       // the hull's origin on it (the feet)
    float nx = 0.f, ny = 0.f; // the face's normal (out of it, level)
    bool edge = false;    // on the face's top edge (else on a ledge or a crease beside it, flush with the face)
    bool pressed = false; // it held with the side key pushing into the face (else with no sideways push)
    float offset = 0.f;   // an edge: how far over the face's plane the hull is (units)
    int ticks = 0;        // surf ticks it held in the check
};

class PixelFinder {
public:
    // A new scan around `origin` with the player's hull.
    void start(const sdk::Vec3& origin, const sdk::Vec3& mins, const sdk::Vec3& maxs);
    // Goes on with the scan, `budget` traces at most (a column is never cut in two); true once it is done.
    bool step(const ebsim::World& w, const HullTrace& trace, int budget);
    bool done() const { return phase_ == 2; }
    const std::vector<PixelSpot>& spots() const { return spots_; }
    int faces() const { return static_cast<int>(faces_.size()); }
    int columns() const { return columns_; }
    int edges() const { return edges_; }
    long long traces() const { return traces_; }
    const sdk::Vec3& centre() const { return centre_; }

private:
    struct Face {
        sdk::Vec3 at{}; // the hull's origin where the sweep met it
        float nx = 0.f, ny = 0.f;
    };
    void column(const ebsim::World& w, const HullTrace& trace, const Face& f, float along);
    void add(const PixelSpot& s);

    sdk::Vec3 centre_{}, mins_{}, maxs_{};
    int phase_ = 2; // 0 faces, 1 columns, 2 done
    int dir_ = 0, face_ = 0, col_ = 0;
    int columns_ = 0, edges_ = 0;
    long long traces_ = 0;
    std::vector<Face> faces_;
    std::vector<PixelSpot> spots_;
};

// Surf ticks in a row (up to `ticks`) a hull resting at `at` makes, moving with `along`, the side key pushing into the face (-n) or no key.
int pixel_surf_ticks(const ebsim::World& w, const HullTrace& trace, const sdk::Vec3& at, const sdk::Vec3& along, float nx, float ny, bool press,
                     const sdk::Vec3& mins, const sdk::Vec3& maxs, int ticks);

// The game thread, each command (it works on new ticks only): the scan while "Pixel finder" is on.
void run_pixelfinder(Ctx& c);
// Forgets the scan and the spots (new map, death, the option off).
void reset_pixelfinder();
// The render thread: the spots found so far (around the player, the newest scan's included).
void pixelfinder_spots(std::vector<PixelSpot>& out);
// The render thread: the player's feet as the scan last saw them (false: none yet). A pixel above them cannot be fallen onto.
bool pixelfinder_player(sdk::Vec3& out);

} // namespace feat
