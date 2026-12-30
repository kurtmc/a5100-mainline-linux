// Movies. The app connects to the socket "a5100-film" (in no folder, "abstract"), says what it wants, and gets every new picture of live view as H.264 (h264.h) until one of the two hangs up. So a movie
// begins and ends at once, and nothing is left running if the app dies. It writes the file itself (Movie.java), because only an app has a place in Android's collection of movies.
//
// App to service: two numbers, how many bytes a picture should have on average, and the finest that simple pictures may be ("QP", 14 to 44). Service to app: parts, each with two numbers before it, its size
// and a time in us. The first part is what a decoder needs before the pictures, and in the place of the time stands the size of the first of its two pieces. Then one part for each picture, with its time by the
// kernel's clock that nobody sets (picture_us). All numbers have 32 bits, the high byte first, as Java reads them.
//
// If the processor is busy with something else, pictures are left out. The times stay right, because they are those of the camera program. debug.a5100.film.slow is how many ms more each picture takes, for tests.
#pragma once
#include <arpa/inet.h>
#include <stddef.h>
#include <sys/socket.h>
#include <sys/system_properties.h>
#include <sys/un.h>
#include "../../initramfs/h264.h"

class Film {
    static const int HELPERS = 2, RATE = 25;           // one more thread is the movie's own. The fourth core is for live view
    static const unsigned ROOM = 40 << 10;             // for a line of blocks. Noise as fine as possible needs less
    static const int64_t LONG = 60000000;              // ns. A picture stays in the shared memory for two more, 80 ms

    h264 encoder;
    const uint8_t* picture = nullptr;
    std::vector<uint8_t> out, copy;
    std::vector<unsigned> sizes;
    std::mutex lock;
    std::condition_variable news;
    unsigned row = 0, done = 0;  // the next line of blocks that nobody has begun, and how many are complete
    bool ended = false;
    const std::atomic<int> calm{0};  // nobody waits behind a movie

    // Makes lines of blocks until there are no more.
    void lines(std::unique_lock<std::mutex>& l) {
        while (row < encoder.down) {
            unsigned r = row++;
            l.unlock();
            unsigned size = h264_row(&encoder, picture, r, &out[r * ROOM], ROOM);
            l.lock();
            sizes[r] = size;
            if (++done == encoder.down) news.notify_all();
        }
    }
    void help() {
        std::unique_lock<std::mutex> l(lock);
        while (!ended) {
            lines(l);
            news.wait(l, [&] { return ended || row < encoder.down; });
        }
    }
    static bool send(int to, const void* data, size_t size) {
        for (ssize_t n; size; size -= n, data = static_cast<const uint8_t*>(data) + n)
            if ((n = ::send(to, data, size, MSG_NOSIGNAL)) <= 0) return false;
        return true;
    }
    static bool part(int to, unsigned size, unsigned number) {
        uint32_t head[2] = {htonl(size), htonl(number)};
        return send(to, head, sizeof head);
    }
    static int slow() {
        char v[PROP_VALUE_MAX] = "";
        __system_property_get("debug.a5100.film.slow", v);
        return atoi(v);
    }

    void movie(int to) {
        uint32_t wish[2];
        const live_shared& live = hardware.about();
        uint8_t head[128];
        unsigned first, last = 0, made = 0, missed = 0, left_out = 0, size;
        int64_t long_ago = now(), took = 0, work = 0;
        if (recv(to, wish, sizeof wish, MSG_WAITALL) != sizeof wish) return;
        h264_start(&encoder, live.width, live.height, ntohl(wish[0]), std::min(std::max(int(ntohl(wish[1])), int(H264_FINEST)), int(H264_COARSEST)));
        size = h264_head(&encoder, head, sizeof head, RATE, &first);
        if (!part(to, size, first) || !send(to, head, size)) return;
        out.resize(encoder.down * ROOM);
        sizes.resize(encoder.down);
        row = done = encoder.down;
        ended = false;
        std::thread helpers[HELPERS];
        for (auto& h : helpers) h = std::thread([this] { help(); });
        for (pollfd p = {to, POLLIN, 0}; !poll(&p, 1, 0);) {  // the app says nothing more, so news from it is its end
            unsigned before = last;
            picture = hardware.picture(last, calm);
            if (!picture || last == before) continue;
            unsigned time = live.picture_us[last % LIVE_PICTURES];
            int64_t start = now();
            if (before) missed += last - before - 1;
            if (took > LONG) {
                copy.assign(picture, picture + live.width * live.height * 2);
                picture = copy.data();
            }
            {
                std::unique_lock<std::mutex> l(lock);
                row = done = 0;
                news.notify_all();
                lines(l);
                news.wait(l, [&] { return done == encoder.down; });
            }
            if (int ms = slow()) usleep(ms * 1000);
            size = 0;
            bool whole = true;
            for (unsigned s : sizes) size += s, whole &= s != 0;
            h264_rate(&encoder, whole ? size : encoder.bytes * 4);
            took = now() - start;
            work += took;
            if (!whole) {
                left_out++;
                continue;
            }
            made++;
            bool good = part(to, size, time);
            for (unsigned r = 0; good && r < encoder.down; r++) good = send(to, &out[r * ROOM], sizes[r]);
            if (!good) break;
        }
        {
            std::lock_guard<std::mutex> l(lock);
            ended = true;
            news.notify_all();
        }
        for (auto& h : helpers) h.join();
        SAY("movie: %u pictures in %lld ms, %u missed, %u without room, %lld us for each", made, (long long)(now() - long_ago) / 1000000, missed, left_out, (long long)work / 1000 / std::max(made, 1u));
    }

  public:
    void run() {
        sockaddr_un name = {AF_UNIX, {}};
        static const char NAME[] = "a5100-film";
        memcpy(name.sun_path + 1, NAME, sizeof NAME - 1);
        int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (s < 0 || bind(s, reinterpret_cast<sockaddr*>(&name), offsetof(sockaddr_un, sun_path) + sizeof NAME) || listen(s, 1)) {
            SAY("no movies: %s", strerror(errno));
            return;
        }
        for (;;) {
            int to = accept4(s, nullptr, nullptr, SOCK_CLOEXEC);
            if (to < 0) continue;
            if (hardware.open()) movie(to);
            close(to);
        }
    }
};
