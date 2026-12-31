// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file ND_surface.ispc

#include "attributes.isph"

#include <moonray/rendering/shading/ispc/EvalShader.isph>
#include <moonray/rendering/shading/ispc/MaterialApi.isph>

struct ND_surface
{
    uniform intptr_t mBsdf;
};

export const uniform ND_surface * uniform
ND_surface_get(const uniform Material * uniform material)
{
    return MATERIAL_GET_ISPC_CPTR(ND_surface, material);
}

static void
shade(const uniform Material *      uniform  me,
            uniform ShadingTLState *uniform  tls,
      const varying State                   &state,
            varying BsdfBuilder             &bsdfBuilder)
{
    const uniform ND_surface * uniform data = ND_surface_get(me);
    const uniform Material * uniform bsdf = (const uniform Material * uniform) data->mBsdf;

    // No branch here: a parent mix already opens one, and a branch at the
    // root would make a second subsurface leaf fall back to Lambertian.
    if (bsdf != NULL) {
        // Restored afterwards so a solid surface mixed with this one keeps
        // its own transmission.
        const uniform bool wasThin = BsdfBuilder_isThinGeo(bsdfBuilder);
        if (getAttrThinWalled(me)) {
            BsdfBuilder_setThinGeoEnabled(bsdfBuilder, true);
        }
        shadeMaterial(bsdf, tls, 1, &state, &bsdfBuilder);
        BsdfBuilder_setThinGeoEnabled(bsdfBuilder, wasThin);
    }

    const varying Color edf = evalAttrEdf(me, tls, state);
    if (!isBlack(edf)) {
        BsdfBuilder_addEmission(bsdfBuilder, edf);
    }
}

DEFINE_MATERIAL_SHADER(ND_surface, shade)
