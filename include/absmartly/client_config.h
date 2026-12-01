#pragma once

#include <cstddef>
#include <string>
#include <tuple>
#include <utility>

namespace absmartly {

struct ClientConfig {
    std::string endpoint;
    std::string api_key;
    std::string application;
    std::string environment;
    // Sent as X-Application-Version. The collector reads it as a 64-bit integer, so only a
    // whole number of 1 to 18 digits (surrounding whitespace ignored) is sent; anything else,
    // such as "2.4.1", or no version at all, is sent as "0".
    std::string application_version;
};

// Keep the four-element structured-binding shape published in 1.0.0. application_version
// is reached by name.
template <std::size_t I>
decltype(auto) get(ClientConfig& config) noexcept {
    static_assert(I < 4, "ClientConfig has four structured-binding elements");
    if constexpr (I == 0) return (config.endpoint);
    else if constexpr (I == 1) return (config.api_key);
    else if constexpr (I == 2) return (config.application);
    else return (config.environment);
}

template <std::size_t I>
decltype(auto) get(const ClientConfig& config) noexcept {
    return static_cast<const std::string&>(get<I>(const_cast<ClientConfig&>(config)));
}

template <std::size_t I>
decltype(auto) get(ClientConfig&& config) noexcept {
    return static_cast<std::string&&>(get<I>(config));
}

template <std::size_t I>
decltype(auto) get(const ClientConfig&& config) noexcept {
    return static_cast<const std::string&&>(get<I>(const_cast<ClientConfig&>(config)));
}

} // namespace absmartly

namespace std {

template <>
struct tuple_size<absmartly::ClientConfig> : integral_constant<size_t, 4> {};

template <size_t I>
struct tuple_element<I, absmartly::ClientConfig> {
    using type = string;
};

} // namespace std
