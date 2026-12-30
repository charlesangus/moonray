// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file TestBsdfBuilderBranches.h
#pragma once

#include <cppunit/TestFixture.h>
#include <cppunit/extensions/HelperMacros.h>

namespace moonray {
namespace shading {
namespace unittest {

class TestBsdfBuilderBranches : public CppUnit::TestFixture
{
public:
    void testMixOfTwo();
    void testNestedMix();
    void testLayerOverMix();
    void testMixOverBase();
    void testNoBranches();
    void testZeroWeightBranch();
    void testLobeLimit();
    void testRandomWalkInTwoBranches();
    void testBssrdfLimit();

    CPPUNIT_TEST_SUITE(TestBsdfBuilderBranches);
    CPPUNIT_TEST(testMixOfTwo);
    CPPUNIT_TEST(testNestedMix);
    CPPUNIT_TEST(testLayerOverMix);
    CPPUNIT_TEST(testMixOverBase);
    CPPUNIT_TEST(testNoBranches);
    CPPUNIT_TEST(testZeroWeightBranch);
    CPPUNIT_TEST(testLobeLimit);
    CPPUNIT_TEST(testRandomWalkInTwoBranches);
    CPPUNIT_TEST(testBssrdfLimit);
    CPPUNIT_TEST_SUITE_END();
};

} // namespace unittest
} // namespace shading
} // namespace moonray

