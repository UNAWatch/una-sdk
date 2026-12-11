#include <gtest/gtest.h>

#include "HeadingFilter.hpp"

TEST(HeadingFilter, FirstReadingIsTakenAsItIs)
{
    HeadingFilter f;
    EXPECT_TRUE(f.add(123.0f));
    EXPECT_NEAR(f.value(), 123.0f, 0.01f);
    EXPECT_NEAR(f.reported(), 123.0f, 0.01f);
}

TEST(HeadingFilter, AveragesAcrossNorthAsADirection)
{
    HeadingFilter f;
    f.add(359.0f);
    for (int i = 0; i < 20; ++i) {
        f.add(1.0f);
        f.add(359.0f);
    }
    // The plain mean of 359 and 1 is 180; the direction between them is north.
    EXPECT_LT(HeadingFilter::difference(f.value(), 0.0f), 1.0f);
}

TEST(HeadingFilter, SmallWanderIsNotReported)
{
    HeadingFilter f;
    EXPECT_TRUE(f.add(90.0f));
    EXPECT_FALSE(f.add(90.4f));
    EXPECT_FALSE(f.add(89.7f));
    EXPECT_NEAR(f.reported(), 90.0f, 0.01f);
}

TEST(HeadingFilter, ATurnIsFollowed)
{
    HeadingFilter f;
    f.add(10.0f);
    bool reported = false;
    for (int i = 0; i < 30; ++i) {
        reported = f.add(100.0f) || reported;
    }
    EXPECT_TRUE(reported);
    EXPECT_NEAR(f.reported(), 100.0f, 1.0f);
}

TEST(HeadingFilter, ResetForgetsHistory)
{
    HeadingFilter f;
    f.add(10.0f);
    f.reset();
    EXPECT_TRUE(f.add(200.0f));
    EXPECT_NEAR(f.value(), 200.0f, 0.01f);
}

TEST(HeadingFilter, NormalizeAndDifference)
{
    EXPECT_FLOAT_EQ(HeadingFilter::normalize(-90.0f), 270.0f);
    EXPECT_FLOAT_EQ(HeadingFilter::normalize(720.0f), 0.0f);
    EXPECT_FLOAT_EQ(HeadingFilter::difference(350.0f, 10.0f), 20.0f);
    EXPECT_FLOAT_EQ(HeadingFilter::difference(10.0f, 190.0f), 180.0f);
}

TEST(HeadingFilter, Cardinals)
{
    EXPECT_STREQ(HeadingFilter::cardinal(0.0f), "N");
    EXPECT_STREQ(HeadingFilter::cardinal(359.0f), "N");
    EXPECT_STREQ(HeadingFilter::cardinal(44.0f), "NE");
    EXPECT_STREQ(HeadingFilter::cardinal(90.0f), "E");
    EXPECT_STREQ(HeadingFilter::cardinal(180.0f), "S");
    EXPECT_STREQ(HeadingFilter::cardinal(270.0f), "W");
    EXPECT_STREQ(HeadingFilter::cardinal(-45.0f), "NW");
}
