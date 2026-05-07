#include "MarketDataEvent.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

constexpr std::size_t QueueCapacity = 8192;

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

template <typename T>
class BoundedQueue {
public:
    explicit BoundedQueue(std::size_t capacity = QueueCapacity) : capacity_(capacity) {}

    void push(const T& item) {
        std::unique_lock<std::mutex> lock(mutex_);
        notFull_.wait(lock, [this]() { return queue_.size() < capacity_ || done_; });
        if (done_) {
            return;
        }
        queue_.push(item);
        notEmpty_.notify_one();
    }

    void push(T&& item) {
        std::unique_lock<std::mutex> lock(mutex_);
        notFull_.wait(lock, [this]() { return queue_.size() < capacity_ || done_; });
        if (done_) {
            return;
        }
        queue_.push(std::move(item));
        notEmpty_.notify_one();
    }

    bool pop(T& item) {
        std::unique_lock<std::mutex> lock(mutex_);
        notEmpty_.wait(lock, [this]() { return !queue_.empty() || done_; });
        if (queue_.empty()) {
            return false;
        }
        item = std::move(queue_.front());
        queue_.pop();
        notFull_.notify_one();
        return true;
    }

    void setDone() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            done_ = true;
        }
        notEmpty_.notify_all();
        notFull_.notify_all();
    }

    bool isDone() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return done_;
    }

private:
    std::size_t capacity_;
    mutable std::mutex mutex_;
    std::condition_variable notEmpty_;
    std::condition_variable notFull_;
    std::queue<T> queue_;
    bool done_ = false;
};

using EventQueue = BoundedQueue<MarketDataEvent>;
using EventQueuePtr = std::shared_ptr<EventQueue>;

void processMarketDataEvent(const MarketDataEvent&, std::atomic<uint64_t>& counter) {
    ++counter;
}

void producerWorker(const std::filesystem::path& file, const EventQueuePtr& output) {
    std::ifstream input(file);
    if (!input) {
        std::cerr << "Failed to open input file: " << file.string() << '\n';
        output->setDone();
        return;
    }

    std::string line;
    uint64_t lineNumber = 0;
    while (std::getline(input, line)) {
        ++lineNumber;
        if (!startsWithObject(line)) {
            continue;
        }
        try {
            output->push(parseMarketDataEvent(line));
        } catch (const std::exception& ex) {
            std::cerr << "Parse error in " << file.string() << ':' << lineNumber
                      << ": " << ex.what() << '\n';
        }
    }
    output->setDone();
}

void dispatcherWorker(const EventQueuePtr& input, std::atomic<uint64_t>& counter) {
    MarketDataEvent evt;
    while (input->pop(evt)) {
        processMarketDataEvent(evt, counter);
    }
}

struct HeapEntry {
    MarketDataEvent event;
    std::size_t source = 0;
};

struct HeapCompare {
    bool operator()(const HeapEntry& lhs, const HeapEntry& rhs) const {
        return lhs.event.ts_recv > rhs.event.ts_recv;
    }
};

void flatMergerWorker(const std::vector<EventQueuePtr>& inputs, const EventQueuePtr& output) {
    std::priority_queue<HeapEntry, std::vector<HeapEntry>, HeapCompare> heap;

    for (std::size_t i = 0; i < inputs.size(); ++i) {
        MarketDataEvent evt;
        if (inputs[i]->pop(evt)) {
            heap.push(HeapEntry{std::move(evt), i});
        }
    }

    while (!heap.empty()) {
        HeapEntry entry = heap.top();
        heap.pop();
        const std::size_t source = entry.source;
        output->push(std::move(entry.event));

        MarketDataEvent next;
        if (inputs[source]->pop(next)) {
            heap.push(HeapEntry{std::move(next), source});
        }
    }

    output->setDone();
}

void binaryMergeWorker(const EventQueuePtr& left,
                       const EventQueuePtr& right,
                       const EventQueuePtr& output) {
    MarketDataEvent leftEvent;
    MarketDataEvent rightEvent;
    bool hasLeft = left->pop(leftEvent);
    bool hasRight = right->pop(rightEvent);

    while (hasLeft || hasRight) {
        if (hasLeft && (!hasRight || leftEvent.ts_recv <= rightEvent.ts_recv)) {
            output->push(std::move(leftEvent));
            hasLeft = left->pop(leftEvent);
        } else {
            output->push(std::move(rightEvent));
            hasRight = right->pop(rightEvent);
        }
    }

    output->setDone();
}

EventQueuePtr buildHierarchy(std::vector<EventQueuePtr> current,
                             std::vector<std::thread>& mergerThreads) {
    while (current.size() > 1) {
        std::vector<EventQueuePtr> next;
        for (std::size_t i = 0; i < current.size(); i += 2) {
            if (i + 1 == current.size()) {
                next.push_back(current[i]);
                continue;
            }
            EventQueuePtr output = std::make_shared<EventQueue>();
            mergerThreads.emplace_back(binaryMergeWorker, current[i], current[i + 1], output);
            next.push_back(output);
        }
        current = std::move(next);
    }
    return current.front();
}

struct BenchmarkResult {
    std::string name;
    uint64_t messages = 0;
    double seconds = 0.0;

    double throughput() const {
        return seconds > 0.0 ? static_cast<double>(messages) / seconds : 0.0;
    }
};

BenchmarkResult runFlatBenchmark(const std::vector<std::filesystem::path>& files) {
    std::vector<EventQueuePtr> sourceQueues;
    sourceQueues.reserve(files.size());
    for (std::size_t i = 0; i < files.size(); ++i) {
        sourceQueues.push_back(std::make_shared<EventQueue>());
    }

    EventQueuePtr output = std::make_shared<EventQueue>();
    std::atomic<uint64_t> counter{0};
    std::vector<std::thread> producers;
    producers.reserve(files.size());

    const auto start = std::chrono::high_resolution_clock::now();
    std::thread dispatcher(dispatcherWorker, output, std::ref(counter));
    std::thread merger(flatMergerWorker, std::cref(sourceQueues), output);

    for (std::size_t i = 0; i < files.size(); ++i) {
        producers.emplace_back(producerWorker, files[i], sourceQueues[i]);
    }

    for (std::thread& producer : producers) {
        producer.join();
    }
    merger.join();
    dispatcher.join();
    const auto end = std::chrono::high_resolution_clock::now();

    const std::chrono::duration<double> elapsed = end - start;
    return BenchmarkResult{"flat", counter.load(), elapsed.count()};
}

BenchmarkResult runHierarchyBenchmark(const std::vector<std::filesystem::path>& files) {
    std::vector<EventQueuePtr> sourceQueues;
    sourceQueues.reserve(files.size());
    for (std::size_t i = 0; i < files.size(); ++i) {
        sourceQueues.push_back(std::make_shared<EventQueue>());
    }

    std::vector<std::thread> mergerThreads;
    EventQueuePtr finalOutput = buildHierarchy(sourceQueues, mergerThreads);
    std::atomic<uint64_t> counter{0};
    std::vector<std::thread> producers;
    producers.reserve(files.size());

    const auto start = std::chrono::high_resolution_clock::now();
    std::thread dispatcher(dispatcherWorker, finalOutput, std::ref(counter));

    for (std::size_t i = 0; i < files.size(); ++i) {
        producers.emplace_back(producerWorker, files[i], sourceQueues[i]);
    }

    for (std::thread& producer : producers) {
        producer.join();
    }
    for (std::thread& merger : mergerThreads) {
        merger.join();
    }
    dispatcher.join();
    const auto end = std::chrono::high_resolution_clock::now();

    const std::chrono::duration<double> elapsed = end - start;
    return BenchmarkResult{"hierarchy", counter.load(), elapsed.count()};
}

std::vector<std::filesystem::path> discoverFiles(const std::filesystem::path& folder) {
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(folder)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        const std::filesystem::path path = entry.path();
        const std::string name = path.filename().string();
        const std::string extension = path.extension().string();
        const bool mboJson = name.size() >= 9 && name.substr(name.size() - 9) == ".mbo.json";
        const bool ndjsonLike = extension == ".json" || extension == ".ndjson" ||
                                extension == ".txt";
        if (mboJson || ndjsonLike) {
            files.push_back(path);
        }
    }

    std::sort(files.begin(), files.end(),
              [](const auto& lhs, const auto& rhs) {
                  return lhs.filename().string() < rhs.filename().string();
              });
    return files;
}

void printResults(const std::vector<BenchmarkResult>& results) {
    std::cout << "\nRESULTS\n";
    std::cout << std::left << std::setw(14) << "Strategy"
              << std::right << std::setw(18) << "Messages"
              << std::setw(16) << "Seconds"
              << std::setw(20) << "Msgs/sec" << '\n';

    for (const BenchmarkResult& result : results) {
        std::cout << std::left << std::setw(14) << result.name
                  << std::right << std::setw(18) << result.messages
                  << std::setw(16) << std::fixed << std::setprecision(3)
                  << result.seconds
                  << std::setw(20) << std::fixed << std::setprecision(0)
                  << result.throughput() << '\n';
    }

    if (results.size() == 2) {
        const double ratio = results[1].seconds > 0.0
                                 ? results[1].seconds / results[0].seconds
                                 : 0.0;
        std::cout << "\nSpeedup ratio (hierarchy_time / flat_time): "
                  << std::fixed << std::setprecision(3) << ratio << '\n';
    }
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc < 2 || argc > 3) {
        std::cerr << "Usage: " << argv[0] << " folder/path [flat|hierarchy|both]\n";
        return 1;
    }

    const std::filesystem::path folder(argv[1]);
    const std::string mode = argc == 3 ? argv[2] : "both";
    if (mode != "flat" && mode != "hierarchy" && mode != "both") {
        std::cerr << "Invalid mode: " << mode << ". Expected flat, hierarchy, or both.\n";
        return 1;
    }

    if (!std::filesystem::exists(folder) || !std::filesystem::is_directory(folder)) {
        std::cerr << "Folder does not exist: " << folder.string() << '\n';
        return 1;
    }

    const std::vector<std::filesystem::path> files = discoverFiles(folder);
    if (files.empty()) {
        std::cerr << "No NDJSON-like files found in: " << folder.string() << '\n';
        return 1;
    }

    std::cout << "Files found (" << files.size() << "):\n";
    for (const auto& file : files) {
        std::cout << "  " << file.string() << '\n';
    }

    std::vector<BenchmarkResult> results;
    if (mode == "flat" || mode == "both") {
        results.push_back(runFlatBenchmark(files));
    }
    if (mode == "hierarchy" || mode == "both") {
        results.push_back(runHierarchyBenchmark(files));
    }

    printResults(results);
    return 0;
}
