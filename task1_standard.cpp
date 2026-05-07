#include "MarketDataEvent.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

struct JsonValue {
    enum class Type { Null, String, Number, Object };

    Type type = Type::Null;
    std::string text;
    std::unordered_map<std::string, JsonValue> object;

    bool isNull() const { return type == Type::Null; }

    const JsonValue& at(const std::string& key) const {
        const auto it = object.find(key);
        if (it == object.end()) {
            throw std::runtime_error("missing JSON key: " + key);
        }
        return it->second;
    }

    std::string asString() const {
        if (type != Type::String) {
            throw std::runtime_error("expected JSON string");
        }
        return text;
    }

    uint64_t asUint64() const {
        if (type != Type::Number && type != Type::String) {
            throw std::runtime_error("expected JSON unsigned integer");
        }
        return std::stoull(text);
    }

    int32_t asInt32() const {
        if (type != Type::Number && type != Type::String) {
            throw std::runtime_error("expected JSON integer");
        }
        return static_cast<int32_t>(std::stol(text));
    }

    double asDouble() const {
        if (type != Type::Number && type != Type::String) {
            throw std::runtime_error("expected JSON decimal");
        }
        return std::stod(text);
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& input) : input_(input) {}

    JsonValue parse() {
        skipWhitespace();
        JsonValue value = parseValue();
        skipWhitespace();
        if (pos_ != input_.size()) {
            throw std::runtime_error("trailing characters after JSON value");
        }
        return value;
    }

private:
    const std::string& input_;
    std::size_t pos_ = 0;

    void skipWhitespace() {
        while (pos_ < input_.size() &&
               std::isspace(static_cast<unsigned char>(input_[pos_])) != 0) {
            ++pos_;
        }
    }

    char peek() const {
        if (pos_ >= input_.size()) {
            throw std::runtime_error("unexpected end of JSON input");
        }
        return input_[pos_];
    }

    char get() {
        const char c = peek();
        ++pos_;
        return c;
    }

    void expect(char expected) {
        const char actual = get();
        if (actual != expected) {
            throw std::runtime_error(std::string("expected '") + expected +
                                     "', got '" + actual + "'");
        }
    }

    JsonValue parseValue() {
        skipWhitespace();
        const char c = peek();
        if (c == '{') {
            return parseObject();
        }
        if (c == '"') {
            JsonValue value;
            value.type = JsonValue::Type::String;
            value.text = parseString();
            return value;
        }
        if (c == 'n') {
            parseNull();
            return JsonValue{};
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c)) != 0) {
            JsonValue value;
            value.type = JsonValue::Type::Number;
            value.text = parseNumber();
            return value;
        }
        throw std::runtime_error("unexpected JSON value");
    }

    JsonValue parseObject() {
        JsonValue value;
        value.type = JsonValue::Type::Object;
        expect('{');
        skipWhitespace();
        if (peek() == '}') {
            ++pos_;
            return value;
        }

        while (true) {
            skipWhitespace();
            const std::string key = parseString();
            skipWhitespace();
            expect(':');
            value.object.emplace(key, parseValue());
            skipWhitespace();
            const char c = get();
            if (c == '}') {
                break;
            }
            if (c != ',') {
                throw std::runtime_error("expected ',' or '}' in object");
            }
        }
        return value;
    }

    std::string parseString() {
        expect('"');
        std::string out;
        while (true) {
            const char c = get();
            if (c == '"') {
                break;
            }
            if (c != '\\') {
                out.push_back(c);
                continue;
            }

            const char escaped = get();
            switch (escaped) {
                case '"':
                case '\\':
                case '/':
                    out.push_back(escaped);
                    break;
                case 'b':
                    out.push_back('\b');
                    break;
                case 'f':
                    out.push_back('\f');
                    break;
                case 'n':
                    out.push_back('\n');
                    break;
                case 'r':
                    out.push_back('\r');
                    break;
                case 't':
                    out.push_back('\t');
                    break;
                case 'u':
                    for (int i = 0; i < 4; ++i) {
                        const char hex = get();
                        if (std::isxdigit(static_cast<unsigned char>(hex)) == 0) {
                            throw std::runtime_error("invalid unicode escape");
                        }
                    }
                    out.push_back('?');
                    break;
                default:
                    throw std::runtime_error("invalid string escape");
            }
        }
        return out;
    }

    std::string parseNumber() {
        const std::size_t start = pos_;
        if (input_[pos_] == '-') {
            ++pos_;
        }
        while (pos_ < input_.size() &&
               std::isdigit(static_cast<unsigned char>(input_[pos_])) != 0) {
            ++pos_;
        }
        if (pos_ < input_.size() && input_[pos_] == '.') {
            ++pos_;
            while (pos_ < input_.size() &&
                   std::isdigit(static_cast<unsigned char>(input_[pos_])) != 0) {
                ++pos_;
            }
        }
        if (pos_ < input_.size() && (input_[pos_] == 'e' || input_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < input_.size() && (input_[pos_] == '+' || input_[pos_] == '-')) {
                ++pos_;
            }
            while (pos_ < input_.size() &&
                   std::isdigit(static_cast<unsigned char>(input_[pos_])) != 0) {
                ++pos_;
            }
        }
        return input_.substr(start, pos_ - start);
    }

    void parseNull() {
        const std::string token = input_.substr(pos_, 4);
        if (token != "null") {
            throw std::runtime_error("expected null");
        }
        pos_ += 4;
    }
};

bool startsWithObject(const std::string& line) {
    for (const char c : line) {
        if (std::isspace(static_cast<unsigned char>(c)) == 0) {
            return c == '{';
        }
    }
    return false;
}

MarketDataEvent parseMarketDataEvent(const std::string& line) {
    const JsonValue root = JsonParser(line).parse();
    const JsonValue& hd = root.at("hd");

    MarketDataEvent evt;
    evt.ts_recv = root.at("ts_recv").asString();
    evt.ts_event = hd.at("ts_event").asString();
    evt.rtype = static_cast<uint8_t>(hd.at("rtype").asUint64());
    evt.publisher_id = static_cast<uint32_t>(hd.at("publisher_id").asUint64());
    evt.instrument_id = static_cast<uint32_t>(hd.at("instrument_id").asUint64());
    evt.action = root.at("action").asString().at(0);
    evt.side = root.at("side").asString().at(0);
    if (!root.at("price").isNull()) {
        evt.price = root.at("price").asDouble();
    }
    evt.size = root.at("size").asUint64();
    evt.channel_id = static_cast<uint32_t>(root.at("channel_id").asUint64());
    evt.order_id = root.at("order_id").asUint64();
    evt.flags = static_cast<uint8_t>(root.at("flags").asUint64());
    evt.ts_in_delta = root.at("ts_in_delta").asInt32();
    evt.sequence = root.at("sequence").asUint64();
    evt.symbol = root.at("symbol").asString();
    return evt;
}

void processMarketDataEvent(const MarketDataEvent& evt) {
    evt.print();
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc != 2) {
        std::cerr << "Usage: " << argv[0] << " path/to/file.mbo.json\n";
        return 1;
    }

    std::ifstream input(argv[1]);
    if (!input) {
        std::cerr << "Failed to open input file: " << argv[1] << '\n';
        return 1;
    }

    std::vector<MarketDataEvent> events;
    std::string line;
    uint64_t totalLines = 0;
    uint64_t parseErrors = 0;

    while (std::getline(input, line)) {
        ++totalLines;
        if (!startsWithObject(line)) {
            continue;
        }
        try {
            events.push_back(parseMarketDataEvent(line));
        } catch (const std::exception& ex) {
            ++parseErrors;
            std::cerr << "Parse error on line " << totalLines << ": " << ex.what()
                      << '\n';
        }
    }

    std::cout << "FIRST 10 MarketDataEvents\n";
    const std::size_t firstCount = std::min<std::size_t>(10, events.size());
    for (std::size_t i = 0; i < firstCount; ++i) {
        processMarketDataEvent(events[i]);
    }

    std::cout << "\nLAST 10 MarketDataEvents\n";
    const std::size_t lastCount = std::min<std::size_t>(10, events.size());
    const std::size_t start = events.size() - lastCount;
    for (std::size_t i = start; i < events.size(); ++i) {
        processMarketDataEvent(events[i]);
    }

    std::cout << "\nSUMMARY\n";
    std::cout << "Total lines read: " << totalLines << '\n';
    std::cout << "Total events parsed: " << events.size() << '\n';
    std::cout << "Parse errors: " << parseErrors << '\n';
    std::cout << "First event ts_recv: "
              << (events.empty() ? "N/A" : events.front().ts_recv) << '\n';
    std::cout << "Last event ts_recv: "
              << (events.empty() ? "N/A" : events.back().ts_recv) << '\n';

    return parseErrors == 0 ? 0 : 2;
}
