// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "bsdf/Bsdf.h"
#include "bsdf/Fresnel.h"
#include "bsdf/under/BsdfUnderClearcoat.h"
#include "bsdf/under/BsdfUnderClearcoatTransmission.h"
#include "bssrdf/Bssrdf.h"
#include "bssrdf/VolumeSubsurface.h"

#include <scene_rdl2/common/math/Color.h>
#include <scene_rdl2/common/math/Math.h>
#include <scene_rdl2/common/platform/Platform.h> // finline
#include <scene_rdl2/render/util/Arena.h>

namespace moonray {
namespace shading {

// Abstract base class. Objects of this type serve to
// handle the attenuation of a BsdfLobe or Bssrdf or VolumeSubsurface
class LobeAttenuator
{
public:
    LobeAttenuator():
        mN(0.0f, 0.0f, 1.0f),
        mOneMinusFresnel(nullptr)
    {}

    LobeAttenuator(const scene_rdl2::math::Vec3f& N):
        mN(N),
        mOneMinusFresnel(nullptr)
    {}

    // Make this an abstract class not be instantiated
    virtual ~LobeAttenuator() =0;

    // Default Attenuation Operators
    // Can be Overridden by Child Attenuators
    virtual BsdfLobe*
    operator() (scene_rdl2::alloc::Arena * arena,
                BsdfLobe* lobe) const
    {
        if (mOneMinusFresnel == nullptr)
            return lobe;

        // Default BSDF Attenuator
        lobe = arena->allocWithArgs<UnderBsdfLobe>(lobe, mN);
        lobe->setFresnel(mOneMinusFresnel);
        return lobe;
    }

    virtual void
    operator() (scene_rdl2::alloc::Arena * arena,
                Bssrdf* bssrdf) const
    {
        if (mOneMinusFresnel == nullptr)
            return;

        // Default BSSRDF Attenuator
        auto fresnel =
            static_cast<MultipleTransmissionFresnel*>(bssrdf->getTransmissionFresnel());
        // Assumes all BSSRDF's have a MultipleTransmissionFresnel attached.
        MNRY_ASSERT(fresnel);
        fresnel->add(mOneMinusFresnel);
    }

    virtual void
    operator() (scene_rdl2::alloc::Arena * arena,
                VolumeSubsurface* vs) const
    {
        if (mOneMinusFresnel == nullptr)
            return;

        // Default VolumeSubsurface Attenuator
        auto fresnel =
            static_cast<MultipleTransmissionFresnel*>(vs->getTransmissionFresnel());
        // Assumes all VS's have a MultipleTransmissionFresnel attached.
        MNRY_ASSERT(fresnel);
        fresnel->add(mOneMinusFresnel);
    }

    const scene_rdl2::math::Vec3f& getN() const { return mN; }
    const Fresnel* getOneMinusFresnel() const { return mOneMinusFresnel; }

    LobeAttenuator(const LobeAttenuator& other) =delete;
    LobeAttenuator& operator=(const LobeAttenuator& other) =delete;

protected:
    scene_rdl2::math::Vec3f mN;
    Fresnel*    mOneMinusFresnel;
};

// Compulsary definition of a pure virtual destructor to abstract the base class
LobeAttenuator::~LobeAttenuator() {}

class SimpleAttenuator : public LobeAttenuator
{
public:
    SimpleAttenuator(scene_rdl2::alloc::Arena *arena,
                     const scene_rdl2::math::Vec3f& N,
                     float roughness,
                     Fresnel * fresnel) :
        LobeAttenuator(N)
    {
        if (scene_rdl2::math::isZero(roughness)) {
            mOneMinusFresnel = arena->allocWithArgs<OneMinusFresnel>(fresnel);
        } else {
            mOneMinusFresnel = arena->allocWithArgs<OneMinusRoughFresnel>(fresnel, roughness);
        }
    }

    SimpleAttenuator(const SimpleAttenuator& other) =delete;
    SimpleAttenuator& operator=(const SimpleAttenuator& other) =delete;

    ~SimpleAttenuator() override {}

    // Use Standard Attenuation Operations
    using LobeAttenuator::operator();
};

class HairAttenuator : public LobeAttenuator
{
public:
    HairAttenuator(scene_rdl2::alloc::Arena *arena,
                   Fresnel * fresnel) :
        LobeAttenuator()
    {
        if (fresnel != nullptr) {
            mOneMinusFresnel = arena->allocWithArgs<OneMinusFresnel>(fresnel);
        }
    }

    HairAttenuator(const HairAttenuator& other) =delete;
    HairAttenuator& operator=(const HairAttenuator& other) =delete;

    ~HairAttenuator() override {}

    // Use Standard Attenuation Operations
    using LobeAttenuator::operator();

    // Override BSDF Attenuation
    // Does not use UnderBsdfLobe
    BsdfLobe*
    operator() (scene_rdl2::alloc::Arena * arena, BsdfLobe* lobe) const override
    {
        lobe->setFresnel(mOneMinusFresnel);
        return lobe;
    }
};

class VelvetAttenuator : public LobeAttenuator
{
public:
    VelvetAttenuator(scene_rdl2::alloc::Arena *arena,
                     const VelvetBRDF& velvet,
                     float weight) :
        LobeAttenuator(velvet.getN())
    {
        if (velvet.getUseAbsorbingFibers() == false) {
            // Lets more energy through based on the velvet color
            const scene_rdl2::math::Color& c = velvet.getColor();
            weight *= scene_rdl2::math::max(c.r,
                      scene_rdl2::math::max(c.g,
                                c.b));
        }
        mOneMinusFresnel =
            arena->allocWithArgs<OneMinusVelvetFresnel>(velvet.getRoughness());

        mOneMinusFresnel->setWeight(weight);
    }

    VelvetAttenuator(const VelvetAttenuator& other) =delete;
    VelvetAttenuator& operator=(const VelvetAttenuator& other) =delete;

    ~VelvetAttenuator() override {}

    // Use Standard Attenuation Operations
    using LobeAttenuator::operator();
};

class ClearcoatAttenuator : public LobeAttenuator
{
public:
    ClearcoatAttenuator(
            scene_rdl2::alloc::Arena *arena,
            const scene_rdl2::math::Vec3f& N,
            float roughness,
            float etaI,
            float etaT,
            bool refracts,
            float thickness,
            const scene_rdl2::math::Color& attenuationColor,
            float weight,
            Fresnel * fresnel) :
        LobeAttenuator(N),
        mEtaI(etaI),
        mEtaT(etaT),
        mRefracts(refracts),
        mThickness(thickness),
        mAttenuationColor(attenuationColor),
        mAttenuationWeight(weight)
    {
        if (scene_rdl2::math::isZero(roughness)) {
            mOneMinusFresnel = arena->allocWithArgs<OneMinusFresnel>(fresnel);
        } else {
            mOneMinusFresnel =
                arena->allocWithArgs<OneMinusRoughFresnel>(fresnel, roughness);
        }
    }

    ClearcoatAttenuator(const ClearcoatAttenuator& other) =delete;
    ClearcoatAttenuator& operator=(const ClearcoatAttenuator& other) =delete;

    ~ClearcoatAttenuator() override {}

    // Use Standard Attenuation Operations
    using LobeAttenuator::operator();

    // Overrride BSDF Attenuation
    BsdfLobe*
    operator() (scene_rdl2::alloc::Arena * arena, BsdfLobe* lobe) const override
    {
        if (mRefracts && !scene_rdl2::math::isEqual(mEtaI, mEtaT)) {
            const bool isReflectionLobe = lobe->matchesFlag(BsdfLobe::REFLECTION);
            if (isReflectionLobe) {
                lobe = arena->allocWithArgs<UnderClearcoatBsdfLobe>(
                        lobe, arena, mN,
                        mEtaI, mEtaT,
                        mThickness, mAttenuationColor, mAttenuationWeight);
            } else {
                // we are wrapping a transmission lobe
                lobe = arena->allocWithArgs<UnderClearcoatTransmissionBsdfLobe>(
                        lobe, arena, mN,
                        mEtaI, mEtaT,
                        mThickness, mAttenuationColor, mAttenuationWeight);
            }
        } else {
            // no refraction
            lobe = arena->allocWithArgs<UnderBsdfLobe>(lobe,
                                                       mN,
                                                       mThickness,
                                                       mAttenuationColor,
                                                       mAttenuationWeight);
        }

        lobe->setFresnel(mOneMinusFresnel);

        return lobe;
    }

    // We don't currently support doing proper clearcoat refraction/absorption
    // with Subsurface - but for now we at least use standard attenuation

private:
    float                       mEtaI;
    float                       mEtaT;
    bool                        mRefracts;
    float                       mThickness;
    scene_rdl2::math::Color     mAttenuationColor;
    float                       mAttenuationWeight;
};

// Transmission through a group of weighted branches, seen by the layers
// below the group:
//     T(c) = max(0, 1 - sum_i w_i * (1 - s_i * prod_k T_ik(c)))
// where w_i is a branch's weight, s_i its scalar transmittance and T_ik
// the OneMinus* Fresnels of the attenuators it added. For a mix, whose
// weights sum to 1, this is the weighted average of the branches'
// transmittances. Branches with no attenuators fold into the constant base.
class BranchMixFresnel : public Fresnel
{
public:
    static constexpr int sMaxTerms = 16;
    static constexpr int sMaxFresnels = 16;

    BranchMixFresnel() :
        Fresnel(PROPERTY_NONE),
        mBase(scene_rdl2::math::sWhite),
        mTermCount(0),
        mFresnelCount(0)
    {}

    finline void addConstant(const scene_rdl2::math::Color& c) { mBase += c; }

    finline bool startTerm(const scene_rdl2::math::Color& weight)
    {
        if (mTermCount >= sMaxTerms) { return false; }
        mTermWeight[mTermCount] = weight;
        mTermEnd[mTermCount] = mFresnelCount;
        ++mTermCount;
        return true;
    }

    // A Fresnel past capacity is dropped, which lets a little more light
    // through instead of failing the shade.
    finline void addToTerm(const Fresnel* fresnel)
    {
        MNRY_ASSERT(mTermCount > 0);
        if (mFresnelCount >= sMaxFresnels) { return; }
        mFresnels[mFresnelCount++] = fresnel;
        mTermEnd[mTermCount - 1] = mFresnelCount;
    }

    finline int getTermCount() const { return mTermCount; }
    finline const scene_rdl2::math::Color& getBase() const { return mBase; }

    // The value T(c) takes when every attenuator transmits fully.
    finline scene_rdl2::math::Color getUpperBound() const
    {
        scene_rdl2::math::Color result = mBase;
        for (int i = 0; i < mTermCount; ++i) {
            result += mTermWeight[i];
        }
        return result;
    }

    finline scene_rdl2::math::Color eval(float cosThetaI) const override
    {
        scene_rdl2::math::Color result = mBase;
        int f = 0;
        for (int i = 0; i < mTermCount; ++i) {
            scene_rdl2::math::Color term = mTermWeight[i];
            for (; f < mTermEnd[i]; ++f) {
                term *= mFresnels[f]->eval(cosThetaI);
            }
            result += term;
        }
        return scene_rdl2::math::Color(scene_rdl2::math::max(result.r, 0.0f),
                                       scene_rdl2::math::max(result.g, 0.0f),
                                       scene_rdl2::math::max(result.b, 0.0f));
    }

    finline void getProperty(Property prop, float *dest) const override {}

    void show(std::ostream& os, const std::string& indent) const override
    {
        os << indent << "{BranchMixFresnel}" << " " << this
           << " base: " << mBase.r << " " << mBase.g << " " << mBase.b << "\n";
        int f = 0;
        for (int i = 0; i < mTermCount; ++i) {
            os << indent << "    term weight: " << mTermWeight[i].r << " "
               << mTermWeight[i].g << " " << mTermWeight[i].b << "\n";
            for (; f < mTermEnd[i]; ++f) {
                mFresnels[f]->show(os, indent + "        ");
            }
        }
    }

private:
    scene_rdl2::math::Color mBase;
    scene_rdl2::math::Color mTermWeight[sMaxTerms];
    int mTermEnd[sMaxTerms];
    const Fresnel* mFresnels[sMaxFresnels];
    int mTermCount;
    int mFresnelCount;
};

// Stands in for all the attenuators added inside a group of branches.
// A single normal is used for the whole group, and clearcoat refraction and
// absorption inside a branch reduce to their Fresnel term.
class BranchMixAttenuator : public LobeAttenuator
{
public:
    BranchMixAttenuator(const scene_rdl2::math::Vec3f& N,
                        BranchMixFresnel* fresnel) :
        LobeAttenuator(N)
    {
        mOneMinusFresnel = fresnel;
    }

    BranchMixAttenuator(const BranchMixAttenuator& other) =delete;
    BranchMixAttenuator& operator=(const BranchMixAttenuator& other) =delete;

    ~BranchMixAttenuator() override {}

    using LobeAttenuator::operator();
};

} // end namespace shading
} // end namespace moonray

