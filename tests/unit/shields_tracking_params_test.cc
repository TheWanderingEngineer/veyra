// Covers: PRIV-012 (tracking-parameter stripping on navigations).

#include "app/features/shields/core/tracking_params.h"

#include <string>

#include "tests/gtest/include/gtest/gtest.h"

using veyra::shields::IsTrackingParam;
using veyra::shields::StripTrackingParams;

TEST(ShieldsParams, KnownParams) {
  for (const char* p : {"utm_source", "utm_medium", "utm_campaign", "utm_term", "utm_content",
                        "utm_id", "fbclid", "gclid", "dclid", "gbraid", "wbraid", "msclkid",
                        "mc_eid", "mc_cid", "igshid", "yclid", "_hsenc", "_hsmi", "twclid",
                        "ttclid", "li_fat_id", "mkt_tok", "__hstc", "__hssc", "__hsfp", "_gl",
                        "srsltid", "oly_anon_id", "oly_enc_id", "vero_id", "wickedid",
                        "rb_clickid", "s_cid", "ss_email_id", "hsCtaTracking", "irclickid",
                        "_openstat", "ymclid", "gclsrc", "ef_id", "igsh", "vero_conv",
                        "_branch_match_id"}) {
    EXPECT_TRUE(IsTrackingParam(p)) << p;
  }
  for (const char* p : {"utm_", "utm", "q", "id", "page", "ref", "UTM_SOURCE", "fbclid2",
                        "gclid_", "source", "v", "t"}) {
    EXPECT_FALSE(IsTrackingParam(p)) << p;
  }
}

TEST(ShieldsParams, Strip) {
  EXPECT_EQ(StripTrackingParams("https://a.test/p?utm_source=x&id=5&fbclid=abc#frag"),
            "https://a.test/p?id=5#frag");
  EXPECT_EQ(StripTrackingParams("https://a.test/?gclid=1"), "https://a.test/");
  EXPECT_EQ(StripTrackingParams("https://a.test/?gclid=1#top"), "https://a.test/#top");
  EXPECT_EQ(StripTrackingParams("http://a.test/x?a=1&utm_medium&b=2"), "http://a.test/x?a=1&b=2");
  EXPECT_EQ(StripTrackingParams("https://a.test/?a=1&&utm_term=z&"), "https://a.test/?a=1");
  // Order of the other parameters and their encoding are kept.
  EXPECT_EQ(StripTrackingParams("https://a.test/?z=%20&mc_eid=1&a=b%26c"),
            "https://a.test/?z=%20&a=b%26c");
  // Nothing to remove.
  EXPECT_FALSE(StripTrackingParams("https://a.test/?id=1&q=utm_source"));
  EXPECT_FALSE(StripTrackingParams("https://a.test/path"));
  EXPECT_FALSE(StripTrackingParams("https://a.test/#utm_source=x"));
  // Only http(s).
  EXPECT_FALSE(StripTrackingParams("ftp://a.test/?utm_source=x"));
  EXPECT_FALSE(StripTrackingParams("veyra://settings/?utm_source=x"));
  EXPECT_EQ(StripTrackingParams("HTTPS://a.test/?utm_source=x"), "HTTPS://a.test/");
  // Idempotent.
  const auto once = StripTrackingParams("https://a.test/?utm_source=x&k=1");
  ASSERT_TRUE(once);
  EXPECT_FALSE(StripTrackingParams(*once));
}
