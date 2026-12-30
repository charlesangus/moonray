// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

/// @file TestClosureSubsurface.h
#pragma once

#include <cppunit/TestFixture.h>
#include <cppunit/extensions/HelperMacros.h>

namespace moonray {
namespace shading {
namespace unittest {

class TestClosureSubsurface : public CppUnit::TestFixture
{
public:
    void testAttributes();
    void testOneBssrdf();
    void testWeight();
    void testMixKeepsBothWeights();
    void testArtisticIor();

    CPPUNIT_TEST_SUITE(TestClosureSubsurface);
    CPPUNIT_TEST(testAttributes);
    CPPUNIT_TEST(testOneBssrdf);
    CPPUNIT_TEST(testWeight);
    CPPUNIT_TEST(testMixKeepsBothWeights);
    CPPUNIT_TEST(testArtisticIor);
    CPPUNIT_TEST_SUITE_END();
};

} // namespace unittest
} // namespace shading
} // namespace moonray
