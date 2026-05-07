#ifndef MARKET_DATA_EVENT_HPP
#define MARKET_DATA_EVENT_HPP

#include <cstdint>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

struct MarketDataEvent {
    std::string ts_recv;
    std::string ts_event;

    uint8_t rtype = 0;
    uint32_t publisher_id = 0;
    uint32_t instrument_id = 0;

    char action = 'N';
    char side = 'N';
    std::optional<double> price;
    uint64_t size = 0;
    uint32_t channel_id = 0;
    uint64_t order_id = 0;
    uint8_t flags = 0;
    int32_t ts_in_delta = 0;
    uint64_t sequence = 0;
    std::string symbol;

    std::string flagsString() const {
        if (flags == 0) {
            return "NONE";
        }

        const std::vector<std::pair<uint8_t, std::string>> names = {
            {0x80, "F_LAST"},
            {0x40, "F_TOB"},
            {0x20, "F_SNAPSHOT"},
            {0x10, "F_MBP"},
            {0x08, "F_BAD_TS_RECV"},
            {0x04, "F_MAYBE_BAD_BOOK"},
            {0x02, "F_PUBLISHER_SPECIFIC"},
            {0x01, "RESERVED"}};

        std::ostringstream out;
        bool first = true;
        for (const auto& item : names) {
            if ((flags & item.first) != 0) {
                if (!first) {
                    out << "|";
                }
                out << item.second;
                first = false;
            }
        }
        return out.str();
    }

    void print(std::ostream& os = std::cout) const {
        os << "ts_recv=" << ts_recv
           << " ts_event=" << ts_event
           << " symbol=\"" << symbol << "\""
           << " instrument_id=" << instrument_id
           << " action=" << action
           << " side=" << side
           << " price=";

        if (price.has_value()) {
            os << std::fixed << std::setprecision(9) << price.value();
        } else {
            os << "null";
        }

        os << " size=" << size
           << " order_id=" << order_id
           << " sequence=" << sequence
           << " flags=0x" << std::uppercase << std::hex << std::setw(2)
           << std::setfill('0') << static_cast<unsigned int>(flags)
           << std::nouppercase << std::dec << std::setfill(' ')
           << "(" << flagsString() << ")"
           << '\n';
    }
};

#endif
