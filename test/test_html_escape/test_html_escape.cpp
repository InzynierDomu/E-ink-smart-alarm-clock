#include <gtest/gtest.h>

#include "../../src/html_escape.h"

TEST(Html_escape_test, plain_text_is_unchanged)
{
  EXPECT_EQ("", escape_html(""));
  EXPECT_EQ("Dom 2.4GHz zażółć!#%", escape_html("Dom 2.4GHz zażółć!#%"));
}

TEST(Html_escape_test, quote_cannot_close_the_attribute)
{
  EXPECT_EQ("pa&quot;ss&#39;word", escape_html("pa\"ss'word"));
}

TEST(Html_escape_test, markup_characters_are_escaped)
{
  EXPECT_EQ("&lt;b&gt;", escape_html("<b>"));
}

TEST(Html_escape_test, ampersand_is_escaped_once)
{
  EXPECT_EQ("a=1&amp;b=2&amp;amp;", escape_html("a=1&b=2&amp;"));
}
