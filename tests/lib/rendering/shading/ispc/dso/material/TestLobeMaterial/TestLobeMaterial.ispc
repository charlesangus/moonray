// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file TestLobeMaterial.ispc

#include "attributes.isph"

#include <moonray/rendering/shading/ispc/MaterialApi.isph>

static void
shade(const uniform Material *      uniform  me,
            uniform ShadingTLState *uniform  tls,
      const varying State                   &state,
            varying BsdfBuilder             &bsdfBuilder)
{
    const varying Vec3f N = getN(state);
    const varying float weight = evalAttrWeight(me, tls, state);
    if (getAttrMirror(me)) {
        varying MirrorBRDF mirror;
        MirrorBRDF_init(mirror, N, 1.5f);
        BsdfBuilder_addMirrorBRDF(bsdfBuilder, mirror, weight, BSDFBUILDER_PHYSICAL, 0);
    } else {
        varying LambertianBRDF lambert;
        const varying Color albedo = Color_ctor(0.5f);
        LambertianBRDF_init(lambert, N, albedo);
        BsdfBuilder_addLambertianBRDF(bsdfBuilder, lambert, weight, BSDFBUILDER_PHYSICAL, 0);
    }
}

DEFINE_MATERIAL_SHADER(TestLobeMaterial, shade)
