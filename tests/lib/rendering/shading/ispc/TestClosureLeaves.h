// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file TestClosureLeaves.h
#pragma once

#include <cppunit/TestFixture.h>
#include <cppunit/extensions/HelperMacros.h>

namespace moonray {
namespace shading {
namespace unittest {

class TestClosureLeaves : public CppUnit::TestFixture
{
public:
    void testAttributes();
    void testOrenNayar();
    void testOrenNayarRoughnessIsSigma();
    void testBurley();
    void testTranslucent();
    void testSheen();
    void testSheenOverBase();
    void testWeightClamped();
    void testUnsetNormal();

    CPPUNIT_TEST_SUITE(TestClosureLeaves);
    CPPUNIT_TEST(testAttributes);
    CPPUNIT_TEST(testOrenNayar);
    CPPUNIT_TEST(testOrenNayarRoughnessIsSigma);
    CPPUNIT_TEST(testBurley);
    CPPUNIT_TEST(testTranslucent);
    CPPUNIT_TEST(testSheen);
    CPPUNIT_TEST(testSheenOverBase);
    CPPUNIT_TEST(testWeightClamped);
    CPPUNIT_TEST(testUnsetNormal);
    CPPUNIT_TEST_SUITE_END();
};

} // namespace unittest
} // namespace shading
} // namespace moonray
