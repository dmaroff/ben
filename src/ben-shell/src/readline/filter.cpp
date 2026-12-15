#include "readline/filter.hpp"

#include <utility>

namespace ben::shell::readline
{

namespace
{

constexpr char kEscape = '\x1b';
constexpr char kBell = '\x07';
constexpr char kBackslash = '\\';
constexpr std::string_view kMessagePrefix = "\x1b]7777;";

} // namespace

FilterOutput MessageFilter::push(std::string_view chunk)
{
    FilterOutput output;
    for (char byte : chunk)
    {
        feed(byte, output);
    }
    return output;
}

std::string MessageFilter::finish()
{
    state_ = State::Normal;
    return std::exchange(pending_, std::string());
}

void MessageFilter::feed(char byte, FilterOutput& output)
{
    // Each pass either consumes the byte and returns, or abandons the sequence and reads
    // the same byte again from the normal state.
    while (true)
    {
        switch (state_)
        {
            case State::Normal:
                if (byte == kEscape)
                {
                    pending_.push_back(byte);
                    state_ = State::Escape;
                }
                else
                {
                    output.display.push_back(byte);
                }
                return;
            case State::Escape:
                if (byte == ']')
                {
                    pending_.push_back(byte);
                    state_ = State::Prefix;
                    return;
                }
                abandon(output);
                break;
            case State::Prefix:
                if (byte == kMessagePrefix[pending_.size()])
                {
                    pending_.push_back(byte);
                    if (pending_.size() == kMessagePrefix.size())
                    {
                        state_ = State::Body;
                    }
                    return;
                }
                abandon(output);
                break;
            case State::Body:
                if (byte == kBell)
                {
                    complete(0, output);
                    return;
                }
                if (byte == kEscape && has_room())
                {
                    pending_.push_back(byte);
                    state_ = State::BodyEscape;
                    return;
                }
                if (byte >= ' ' && byte <= '~' && has_room())
                {
                    pending_.push_back(byte);
                    return;
                }
                abandon(output);
                break;
            case State::BodyEscape:
                if (byte == kBackslash)
                {
                    complete(1, output);
                    return;
                }
                abandon(output);
                break;
        }
    }
}

bool MessageFilter::has_room() const
{
    return pending_.size() < kMaxMessageLength;
}

void MessageFilter::abandon(FilterOutput& output)
{
    // The current byte is then read again from the normal state, so an ESC that
    // interrupted a sequence can start a new one.
    output.display.append(pending_);
    pending_.clear();
    state_ = State::Normal;
}

void MessageFilter::complete(std::size_t terminator_length, FilterOutput& output)
{
    const std::size_t end = pending_.size() - terminator_length;
    output.payloads.push_back(pending_.substr(kMessagePrefix.size(), end - kMessagePrefix.size()));
    output.payload_offsets.push_back(output.display.size());
    pending_.clear();
    state_ = State::Normal;
}

} // namespace ben::shell::readline
