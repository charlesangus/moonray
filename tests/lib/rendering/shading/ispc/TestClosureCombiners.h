// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file TestClosureCombiners.h
#pragma once

#include <cppunit/TestFixture.h>
#include <cppunit/extensions/HelperMacros.h>

namespace moonray {
namespace shading {
namespace unittest {

class TestClosureCombiners : public CppUnit::TestFixture
{
public:
    void testAttributes();
    void testMix();
    void testMixClamped();
    void testMixUnconnected();
    void testLayer();
    void testLayerDielectricTop();
    void testLayerUnconnectedTop();
    void testAdd();
    void testMultiplyFloat();
    void testMultiplyFloatClamped();
    void testMultiplyColor();
    void testNestedCombiners();
    void testSurface();
    void testSurfaceEmissionOnly();
    void testMixSurfaceshader();

    CPPUNIT_TEST_SUITE(TestClosureCombiners);
    CPPUNIT_TEST(testAttributes);
    CPPUNIT_TEST(testMix);
    CPPUNIT_TEST(testMixClamped);
    CPPUNIT_TEST(testMixUnconnected);
    CPPUNIT_TEST(testLayer);
    CPPUNIT_TEST(testLayerDielectricTop);
    CPPUNIT_TEST(testLayerUnconnectedTop);
    CPPUNIT_TEST(testAdd);
    CPPUNIT_TEST(testMultiplyFloat);
    CPPUNIT_TEST(testMultiplyFloatClamped);
    CPPUNIT_TEST(testMultiplyColor);
    CPPUNIT_TEST(testNestedCombiners);
    CPPUNIT_TEST(testSurface);
    CPPUNIT_TEST(testSurfaceEmissionOnly);
    CPPUNIT_TEST(testMixSurfaceshader);
    CPPUNIT_TEST_SUITE_END();
};

} // namespace unittest
} // namespace shading
} // namespace moonray
