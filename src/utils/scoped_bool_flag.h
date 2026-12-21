#pragma once

namespace lss {

class ScopedBoolFlag {
public:
    explicit ScopedBoolFlag(bool& flag) : flag_(flag) { flag_ = true; }
    ~ScopedBoolFlag() { flag_ = false; }
    ScopedBoolFlag(const ScopedBoolFlag&) = delete;
    ScopedBoolFlag& operator=(const ScopedBoolFlag&) = delete;

private:
    bool& flag_;
};

}  // namespace lss
