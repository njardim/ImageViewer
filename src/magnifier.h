// The magnifier (D-125): a round lens under the pointer that shows the image's pixels larger, a mode
// of the pointer as the color picker is (the two are never on together). Its state and its
// arithmetic; the window gives it the wheel and the renderer draws the lens from the image itself
// (image.frag's lensed()), through the output stage, so it shows exact colours in SDR and HDR. Tested
// alone by tests/unit_tests.cpp (D-102).
#pragma once

#include <array>
#include <cstddef>

class Magnifier {
public:
    // The image's pixels at 2, 5 or 10 device pixels each, as the zoom's percentages count them
    // (100 %: one device pixel per pixel of the file): 2:1, then 5:1 and 10:1 (the owner, D-125).
    static constexpr std::array<int, 3> kFactors = {2, 5, 10};

    bool on() const { return m_on; }
    void setOn(bool on);                                // the factor stays as it was last left
    int factor() const { return kFactors[m_step]; }
    // The wheel's 1/8 degrees over the lens: each whole step of 120 takes the next factor up (away
    // from the user) or down, within the three; true when the factor changed.
    bool wheel(int angleDelta);
    // How many times larger than the view the lens shows the image: `factor` over the zoom shown
    // (device pixels per pixel of the file), never smaller than the view itself.
    static double magnification(int factor, double shownZoom);

private:
    bool m_on = false;
    std::size_t m_step = 0;
    int m_wheel = 0; // wheel angle not yet turned into a step (1/8 degrees)
};
