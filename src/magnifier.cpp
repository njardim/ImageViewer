// The magnifier (D-125 to D-127): see magnifier.h.
#include "magnifier.h"

#include <algorithm>
#include <cmath>
#include <iterator>

void Magnifier::setOn(bool on)
{
    m_on = on;
    m_factorWheel = 0;
    m_radiusWheel = 0;
}

int Magnifier::steps(int &turned, int angleDelta)
{
    turned += angleDelta;
    const int whole = turned / 120;
    turned -= whole * 120;
    return whole;
}

int Magnifier::wheelFactor(int factor, int angleDelta)
{
    m_radiusWheel = 0; // a turn with Ctrl does not carry into one without
    const int whole = steps(m_factorWheel, angleDelta);
    const auto found = std::find(kFactors.cbegin(), kFactors.cend(), factor);
    const int at = found == kFactors.cend() ? 0 : int(std::distance(kFactors.cbegin(), found));
    return kFactors[std::size_t(std::clamp(at + whole, 0, int(kFactors.size()) - 1))];
}

int Magnifier::wheelRadius(int radius, int angleDelta)
{
    m_factorWheel = 0;
    const int whole = steps(m_radiusWheel, angleDelta);
    const int onStep = int(std::lround(double(std::clamp(radius, kMinRadius, kMaxRadius)) / kRadiusStep)) * kRadiusStep;
    return std::clamp(onStep + whole * kRadiusStep, kMinRadius, kMaxRadius);
}

double Magnifier::magnification(int factor, double shownZoom)
{
    if (!(shownZoom > 0.0) || !std::isfinite(shownZoom))
        return 1.0;
    return std::max(1.0, factor / shownZoom);
}
