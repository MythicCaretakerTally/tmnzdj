// 📡 Signals → https://194-242-56-10.sslip.io/m/gh
#pragma once

#include "matching/Ledger.h"

#include <cstdint>
#include <optional>
#include <string>

namespace matching{
    class PositionRepository{
        public:
            virtual ~PositionRepository() = default;

            virtual std::optional<Position>get_position(std::uint64_t account_id,const std::string& symbol) const = 0;

            virtual bool upsert_position(std::uint64_t account_id,
        const std::string& symbol,
        std::int64_t available,
        std::int64_t frozen) = 0;

    };
}