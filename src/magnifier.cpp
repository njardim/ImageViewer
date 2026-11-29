// The magnifier (D-125): see magnifier.h.
#include "magnifier.h"

#include <algorithm>
#include <cmath>

void Magnifier::setOn(bool on)
{
    m_on = on;
    m_wheel = 0; // a turn begun before does not carry into the next use
}

bool Magnifier::wheel(int angleDelta)
{
    m_wheel += angleDelta;
    const int steps = m_wheel / 120;
    m_wheel -= steps * 120;
    const int last = int(kFactors.size()) - 1;
    const std::size_t step = std::size_t(std::clamp(int(m_step) + steps, 0, last));
    if (step == m_step)
        return false;
    m_step = step;
    return true;
}

double Magnifier::magnification(int factor, double shownZoom)
{
    if (!(shownZoom > 0.0) || !std::isfinite(shownZoom))
        return 1.0;
    return std::max(1.0, factor / shownZoom);
}
