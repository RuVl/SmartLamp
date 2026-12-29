#pragma once
// An answer of the panel, kept in pieces and freed piece by piece as it leaves.
//
// Settings builds the page in one block and copies it whole into the response:
// two blocks of up to 6 KB side by side, for every page being opened. Here the
// kilobyte pieces it can also build are what is kept, and each is freed as soon
// as it is on its way.

#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <WebResponseImpl.h>

namespace net
{
    class PanelReply final : public AsyncAbstractResponse
    {
    public:
        // turn: cleared when this reply has left the heap, see SettingsWs::page_.
        explicit PanelReply(PanelReply** turn) : turn_(turn)
        {
            _code = 200;
            setContentType("text/plain");
            if (turn_ != nullptr) *turn_ = this;
        }

        ~PanelReply() override
        {
            drop();
            endTurn();
        }

        PanelReply(const PanelReply&) = delete;
        PanelReply& operator=(const PanelReply&) = delete;

        // The next piece of the answer. All of them before it is sent.
        void add(const uint8_t* data, size_t len)
        {
            if (failed_ || len == 0) return;
            auto* piece = static_cast<Piece*>(malloc(sizeof(Piece) + len));
            if (piece == nullptr)
            {
                // A page with a hole in it is worse than none.
                failed_ = true;
                drop();
                return;
            }
            piece->next = nullptr;
            piece->len = len;
            memcpy(piece + 1, data, len);
            (last_ != nullptr ? last_->next : first_) = piece;
            last_ = piece;
            _contentLength += len;
        }

        [[nodiscard]] size_t size() const { return _contentLength; }
        bool _sourceValid() const override { return !failed_; }

        size_t _fillBuffer(uint8_t* buf, size_t room) override
        {
            size_t done = 0;
            while (first_ != nullptr && done < room)
            {
                const size_t n = std::min(first_->len - sent_, room - done);
                memcpy(buf + done, reinterpret_cast<const uint8_t*>(first_ + 1) + sent_, n);
                done += n;
                sent_ += n;
                if (sent_ == first_->len) dropFirst();
            }
            // The connection lives half a second longer; the next page need not
            // wait for that.
            if (first_ == nullptr) endTurn();
            return done;
        }

    private:
        struct Piece
        {
            Piece* next;
            size_t len;
        };

        void endTurn()
        {
            if (turn_ != nullptr) *turn_ = nullptr;
            turn_ = nullptr;
        }

        void dropFirst()
        {
            Piece* piece = first_;
            first_ = piece->next;
            if (first_ == nullptr) last_ = nullptr;
            sent_ = 0;
            free(piece);
        }

        void drop()
        {
            while (first_ != nullptr) dropFirst();
        }

        PanelReply** turn_;
        Piece* first_ = nullptr;
        Piece* last_ = nullptr;
        size_t sent_ = 0; // of the first piece
        bool failed_ = false;
    };
}
