// Minimal, allocation-free JSON line builder.
//
// The game-state telemetry avoids the C runtime's printf/stdio entirely: the hook path and
// the shutdown path must not depend on CRT state or on the heap. Everything is
// formatted into a fixed stack/heap-free buffer.

#ifndef LSS_GAME_STATE_JSONBUF_H
#define LSS_GAME_STATE_JSONBUF_H

namespace lss::game_state {

// The fixed 16 KiB line budget covers large row and path records. A record
// that does not fit is marked truncated rather than silently presented as
// complete. Each JsonBuf uses stack space; the logger queue uses this bound.
static const unsigned kJsonMax = 16384;

class JsonBuf {
public:
    JsonBuf() { reset(); }

    void reset() {
        len_ = 0;
        truncated_ = false;
        buf_[0] = '\0';
    }

    bool truncated() const { return truncated_; }
    const char* c_str() const { return buf_; }
    unsigned size() const { return len_; }

    void ch(char c) {
        if (len_ + 1u >= kJsonMax) { truncated_ = true; return; }
        buf_[len_++] = c;
        buf_[len_] = '\0';
    }

    void raw(const char* s) {
        if (!s) return;
        while (*s) ch(*s++);
    }

    // Decimal.
    void dec(long long v) {
        char tmp[24];
        unsigned n = 0;
        unsigned long long a;
        bool neg = false;
        if (v < 0) { neg = true; a = (unsigned long long)(-(v + 1)) + 1ull; }
        else       { a = (unsigned long long)v; }
        if (a == 0) tmp[n++] = '0';
        while (a > 0 && n < sizeof(tmp)) { tmp[n++] = (char)('0' + (int)(a % 10ull)); a /= 10ull; }
        if (neg) ch('-');
        while (n > 0) ch(tmp[--n]);
    }

    void hex(unsigned long long v, unsigned digits) {
        static const char* d = "0123456789abcdef";
        char tmp[20];
        unsigned n = 0;
        if (v == 0) tmp[n++] = '0';
        while (v > 0 && n < sizeof(tmp)) { tmp[n++] = d[(unsigned)(v & 0xfull)]; v >>= 4; }
        while (n < digits) tmp[n++] = '0';
        raw("0x");
        while (n > 0) ch(tmp[--n]);
    }

    void boolean(bool b) { raw(b ? "true" : "false"); }

    // JSON byte escapes need four hex digits; hex() adds an invalid 0x prefix.
    void u00(unsigned char c) {
        static const char* d = "0123456789abcdef";
        raw("\\u00");
        ch(d[(c >> 4) & 0x0fu]);
        ch(d[c & 0x0fu]);
    }

    // Escape controls and non-ASCII bytes as JSON so engine bytes remain
    // byte-recoverable without assuming they are valid UTF-8.
    void str(const char* s) {
        ch('"');
        if (s) {
            for (const char* p = s; *p; ++p) {
                unsigned char c = (unsigned char)*p;
                if (c == '"' || c == '\\') { ch('\\'); ch((char)c); }
                else if (c == '\n') raw("\\n");
                else if (c == '\r') raw("\\r");
                else if (c == '\t') raw("\\t");
                else if (c < 0x20 || c >= 0x80) u00(c);
                else ch((char)c);
            }
        }
        ch('"');
    }

    void key(const char* k) { str(k); ch(':'); }

    void kvStr(const char* k, const char* v) { key(k); str(v); ch(','); }
    void kvDec(const char* k, long long v)   { key(k); dec(v); ch(','); }
    // JSON has no hexadecimal literal, so hex values are emitted as strings.
    void kvHex(const char* k, unsigned long long v) {
        key(k);
        ch('"');
        hex(v, 0);
        ch('"');
        ch(',');
    }
    void kvBool(const char* k, bool v)       { key(k); boolean(v); ch(','); }

    // Closes the outermost object AND terminates the line.
    // Do NOT use this for a nested object: it appends '\n', which would split
    // one JSONL record across two physical lines. Use closeNested() instead.
    void closeObject() {
        if (len_ > 0 && buf_[len_ - 1] == ',') { buf_[--len_] = '\0'; }
        ch('}');
        ch('\n');
    }

    // Closes a nested object without terminating the line.
    void closeNested() {
        if (len_ > 0 && buf_[len_ - 1] == ',') { buf_[--len_] = '\0'; }
        ch('}');
    }

private:
    char     buf_[kJsonMax];
    unsigned len_;
    bool     truncated_;
};

} // namespace lss::game_state

#endif // LSS_GAME_STATE_JSONBUF_H
