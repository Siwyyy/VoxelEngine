#pragma once

#include "RHIError.h"

#include <expected>
#include <utility>

namespace voxl
{
    namespace rhi
    {

        template <typename T, typename E = RHIError>
        using Result = std::expected<T, E>;

    } // namespace rhi
} // namespace voxl

#define RHI_CONCAT_IMPL(x, y) x##y
#define RHI_CONCAT(x, y) RHI_CONCAT_IMPL(x, y)

#define RHI_TRY_VOID(expr)                                \
    do                                                    \
    {                                                     \
        auto RHI_CONCAT(_rhi_res_, __LINE__) = (expr);    \
        if (!RHI_CONCAT(_rhi_res_, __LINE__).has_value()) \
        {                                                 \
            return std::unexpected(                       \
                RHI_CONCAT(_rhi_res_, __LINE__).error()); \
        }                                                 \
    } while (false)

#define RHI_TRY_ASSIGN(decl, expr)                    \
    auto RHI_CONCAT(_rhi_res_, __LINE__) = (expr);    \
    if (!RHI_CONCAT(_rhi_res_, __LINE__).has_value()) \
    {                                                 \
        return std::unexpected(                       \
            RHI_CONCAT(_rhi_res_, __LINE__).error()); \
    }                                                 \
    decl = std::move(RHI_CONCAT(_rhi_res_, __LINE__).value())
