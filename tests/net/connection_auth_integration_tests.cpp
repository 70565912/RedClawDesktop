#include "support/auth_pair.h"

namespace {
TEST(ConnectionAuthTransport, CorrectPasswordOpensAllChannelsAndReauthenticationIsRequired) {
    AuthPair pair(true, true);
    for (const auto kind : kinds) EXPECT_FALSE(pair.host.sendDataChannelMessage(kind, "before-auth"));
    pair.start();
    ASSERT_TRUE(pair.wait([&] { return pair.host_open == kinds.size() && pair.client_open == kinds.size(); }));
    EXPECT_EQ(pair.host.authenticationState(), ConnectionAuthState::kAccepted);
    EXPECT_EQ(pair.client.authenticationState(), ConnectionAuthState::kAccepted);
    EXPECT_EQ(pair.host_received, 0U); EXPECT_EQ(pair.client_received, 0U);
    const std::array<std::uint8_t, 1> bytes{42};
    for (const auto kind : kinds) ASSERT_TRUE(pair.host.sendDataChannelBinaryMessage(kind, bytes));
    ASSERT_TRUE(pair.wait([&] { return pair.client_received == kinds.size(); }));
    ASSERT_TRUE(pair.host.retireAndDrain()); ASSERT_TRUE(pair.client.retireAndDrain());
    EXPECT_EQ(pair.host.authenticationState(), ConnectionAuthState::kPending);
    for (const auto kind : kinds) EXPECT_FALSE(pair.host.sendDataChannelBinaryMessage(kind, bytes));
    pair.host_open = 0; pair.client_open = 0;
    pair.start();
    ASSERT_TRUE(pair.wait([&] { return pair.host_open == kinds.size() && pair.client_open == kinds.size(); }));
}
TEST(ConnectionAuthTransport, BoundNavigationSenderCannotMigrateAcrossReconnect) {
    AuthPair pair(true, true);
    EXPECT_FALSE(pair.host.bindDataChannelBinarySender(Kind::kNavigation));
    pair.start();
    ASSERT_TRUE(pair.wait([&] { return pair.host_open == kinds.size() && pair.client_open == kinds.size(); }));
    const auto old_sender = pair.host.bindDataChannelBinarySender(Kind::kNavigation);
    ASSERT_TRUE(old_sender);
    const std::array<std::uint8_t, 1> bytes{42};
    ASSERT_TRUE(old_sender(bytes));
    ASSERT_TRUE(pair.wait([&] { return pair.client_received == 1U; }));
    ASSERT_TRUE(pair.host.retireAndDrain()); ASSERT_TRUE(pair.client.retireAndDrain());
    EXPECT_FALSE(old_sender(bytes));
    EXPECT_FALSE(pair.host.bindDataChannelBinarySender(Kind::kNavigation));
    pair.host_open = 0; pair.client_open = 0;
    pair.start();
    ASSERT_TRUE(pair.wait([&] { return pair.host_open == kinds.size() && pair.client_open == kinds.size(); }));
    EXPECT_FALSE(old_sender(bytes));
    const auto new_sender = pair.host.bindDataChannelBinarySender(Kind::kNavigation);
    ASSERT_TRUE(new_sender); ASSERT_TRUE(new_sender(bytes));
    ASSERT_TRUE(pair.wait([&] { return pair.client_received == 2U; }));
}
TEST(ConnectionAuthTransport, WrongPasswordExposesNoBusinessChannelOrPayload) {
    AuthPair pair(true, true, "incorrect"); pair.start();
    ASSERT_TRUE(pair.wait([&] { return pair.host.authenticationState() == ConnectionAuthState::kRejected
        && pair.client.authenticationState() == ConnectionAuthState::kRejected; }));
    EXPECT_EQ(pair.host_open, 0U); EXPECT_EQ(pair.client_open, 0U);
    EXPECT_EQ(pair.host_received, 0U); EXPECT_EQ(pair.client_received, 0U);
    for (const auto kind : kinds) {
        EXPECT_FALSE(pair.host.sendDataChannelMessage(kind, "blocked"));
        DataChannelTransportStats stats;
        ASSERT_TRUE(pair.host.getDataChannelTransportStats(kind, &stats)); EXPECT_FALSE(stats.open);
    }
    std::atomic<unsigned> closed{0};
    pair.host.onDataChannelClosed([&](auto) { ++closed; });
    pair.client.shutdown();
    ASSERT_TRUE(pair.wait([&] { return closed > 0; }));
    EXPECT_EQ(pair.host.authenticationState(), ConnectionAuthState::kRejected);
}
TEST(ConnectionAuthTransport, BothLegacyDirectionsRejectWithoutExposingProtectedSide) {
    for (const bool new_host : {true, false}) {
        AuthPair pair(new_host, !new_host); pair.start();
        auto& protected_peer = new_host ? pair.host : pair.client;
        ASSERT_TRUE(pair.wait([&] { return protected_peer.authenticationState() == ConnectionAuthState::kRejected; }));
        std::string error; protected_peer.authenticationState(&error);
        EXPECT_EQ(error, "protocol_version_incompatible");
        EXPECT_EQ(new_host ? pair.host_open.load() : pair.client_open.load(), 0U);
        EXPECT_EQ(new_host ? pair.host_received.load() : pair.client_received.load(), 0U);
    }
}
} // namespace
