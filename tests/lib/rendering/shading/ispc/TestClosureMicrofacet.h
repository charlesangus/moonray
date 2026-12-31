// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file TestClosureMicrofacet.h
#pragma once

#include <cppunit/TestFixture.h>
#include <cppunit/extensions/HelperMacros.h>

namespace moonray {
namespace shading {
namespace unittest {

class TestClosureMicrofacet : public CppUnit::TestFixture
{
public:
    void testAttributes();
    void testDielectricScatterModes();
    void testSchlickScatterModes();
    void testConductor();
    void testIsotropicAndAnisotropic();
    void testRoughnessIsSqrtAlpha();
    void testConductorFresnel();
    void testConductorAverageFresnel();
    void testDielectricOverBase();
    void testSchlickOverBase();
    void testZeroWeight();
    void testEnergyCompensationScalesLobes();
    void testEnergyCompensationScalesClosures();

    CPPUNIT_TEST_SUITE(TestClosureMicrofacet);
    CPPUNIT_TEST(testAttributes);
    CPPUNIT_TEST(testDielectricScatterModes);
    CPPUNIT_TEST(testSchlickScatterModes);
    CPPUNIT_TEST(testConductor);
    CPPUNIT_TEST(testIsotropicAndAnisotropic);
    CPPUNIT_TEST(testRoughnessIsSqrtAlpha);
    CPPUNIT_TEST(testConductorFresnel);
    CPPUNIT_TEST(testConductorAverageFresnel);
    CPPUNIT_TEST(testDielectricOverBase);
    CPPUNIT_TEST(testSchlickOverBase);
    CPPUNIT_TEST(testZeroWeight);
    CPPUNIT_TEST(testEnergyCompensationScalesLobes);
    CPPUNIT_TEST(testEnergyCompensationScalesClosures);
    CPPUNIT_TEST_SUITE_END();
};

} // namespace unittest
} // namespace shading
} // namespace moonray
