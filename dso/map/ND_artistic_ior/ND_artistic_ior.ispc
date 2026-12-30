// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_artistic_ior.ispc

#include "attributes.isph"

#include <moonray/rendering/shading/ispc/MapApi.isph>

// "Artist Friendly Metallic Fresnel", Gulbrandsen 2014, as MaterialX's
// mx_artistic_ior computes it, for one channel.
static varying float
artisticIor(const varying float reflectivity,
            const varying float edgeColor,
            const uniform bool extinction)
{
    const varying float r = clamp(reflectivity, 0.f, 0.99f);
    const varying float rSqrt = sqrt(r);
    const varying float nMin = (1.f - r) / (1.f + r);
    const varying float nMax = (1.f + rSqrt) / (1.f - rSqrt);
    const varying float ior = nMax * (1.f - edgeColor) + nMin * edgeColor;
    if (!extinction) {
        return ior;
    }

    const varying float np1 = ior + 1.f;
    const varying float nm1 = ior - 1.f;
    const varying float k2 = (np1 * np1 * r - nm1 * nm1) / (1.f - r);
    return sqrt(max(k2, 0.f));
}

static Color
sample(const uniform Map* uniform map, uniform ShadingTLState* uniform tls, const varying State& state)
{
    const varying Color reflectivity = evalAttrReflectivity(map, tls, state);
    const varying Color edgeColor = evalAttrEdgeColor(map, tls, state);
    const uniform bool extinction = getAttrOutput(map) == 1;

    varying Color result;
    result.r = artisticIor(reflectivity.r, edgeColor.r, extinction);
    result.g = artisticIor(reflectivity.g, edgeColor.g, extinction);
    result.b = artisticIor(reflectivity.b, edgeColor.b, extinction);
    return result;
}

DEFINE_MAP_SHADER(ND_artistic_ior, sample)
