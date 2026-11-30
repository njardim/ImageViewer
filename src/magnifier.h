// The magnifier (D-125 to D-127): a round lens under the pointer that shows the image's pixels larger,
// a mode of the pointer as the color picker is (the two are never on together). Its zoom and its
// radius are preferences (Settings::magnifierZoom, magnifierRadius); this class holds whether it is
// on, turns the wheel into steps of either and does its arithmetic. The window gives it the wheel
// and the renderer draws the lens from the image itself (image.frag's lensed()), through the output
// stage, so it shows exact colours in SDR and HDR. Tested alone by tests/unit_tests.cpp (D-102).
#pragma once

#include <array>

class Magnifier {
public:
    // Its zooms: the image's pixels at 2 to 32 device pixels each, doubling, as the zoom's percentages
    // count them (100 %: one device pixel per pixel of the file): 2:1, 4:1, 8:1, 16:1, 32:1 (the
    // owner, D-127; 2:1, 5:1 and 10:1 in D-125).
    static constexpr std::array<int, 5> kFactors = {2, 4, 8, 16, 32};
    // Its radius in logical pixels: 50 to 250 by 25, the one size in the Settings that does not move
    // by Settings::kSizeStep (the owner, D-126).
    static constexpr int kMinRadius = 50;
    static constexpr int kMaxRadius = 250;
    static constexpr int kRadiusStep = 25;

    bool on() const { return m_on; }
    void setOn(bool on); // a turn of the wheel begun before does not carry into the next use
    // The wheel's 1/8 degrees over the lens: each whole step of 120 takes the next zoom up (away
    // from the user) or down, within kFactors. Returns the factor it leaves, `factor` itself until a
    // whole step is turned or at either end.
    int wheelFactor(int factor, int angleDelta);
    // Ctrl and the wheel: likewise the radius, kRadiusStep a step, within kMinRadius and kMaxRadius.
    int wheelRadius(int radius, int angleDelta);
    // How many times larger than the view the lens shows the image: `factor` over the zoom shown
    // (device pixels per pixel of the file), never smaller than the view itself.
    static double magnification(int factor, double shownZoom);

private:
    static int steps(int &turned, int angleDelta);

    bool m_on = false;
    int m_factorWheel = 0; // wheel angle not yet turned into a step (1/8 degrees), for the factor
    int m_radiusWheel = 0; // and for the radius
};
