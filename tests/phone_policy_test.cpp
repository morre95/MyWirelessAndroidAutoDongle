#include "phonePolicy.h"

#include <cassert>
#include <filesystem>
#include <fstream>
#include <future>
#include <sys/stat.h>

using namespace std::chrono_literals;

static const std::string first = "01:23:45:67:89:AB";
static const std::string other = "AA:BB:CC:DD:EE:FF";
static const std::string third = "12:34:56:78:90:00";

static void historyTest(const std::string& path) {
    PhoneHistory history(path);
    assert(history.known().empty());
    assert(history.remember(first));
    struct stat s{};
    assert(stat(path.c_str(), &s) == 0 && (s.st_mode & 0777) == 0600);
    // Keep an old link, proving that another save of the same favourite
    // doesn't replace the inode, and that a real change is an atomic replace.
    const std::string backup = path + ".old";
    assert(link(path.c_str(), backup.c_str()) == 0);
    const auto inode = s.st_ino;
    assert(history.remember(first));
    assert(stat(path.c_str(), &s) == 0 && s.st_ino == inode);
    assert(history.remember(other));
    assert(stat(path.c_str(), &s) == 0 && s.st_ino != inode);
    assert(PhoneHistory(backup).known() == std::vector<std::string>{first});
    const std::vector<std::string> expected{other, first};
    assert(PhoneHistory(path).known() == expected);
    // A power loss can leave an incomplete temp file. Only load committed data.
    std::ofstream(path + ".tmp") << "incomplete";
    assert(PhoneHistory(path).known() == expected);
    for (const auto& data : std::vector<std::string>{"", "incomplete", first, first+"\ncorrupt\n",
                                                     first+"\n"+first+"\n", std::string(4096, '0')}) {
        std::ofstream(path) << data;
        assert(PhoneHistory(path).known().empty());
    }
    assert(!PhoneHistory(path + "/missing").remember(first));
    assert(!PhoneHistory(path).remember("../escape"));
    // A stale temporary hard link must never cause another file to be truncated.
    assert(unlink((path + ".tmp").c_str()) == 0);
    assert(link(backup.c_str(), (path + ".tmp").c_str()) == 0);
    assert(PhoneHistory(path).remember(other));
    assert(PhoneHistory(backup).known() == std::vector<std::string>{first});
    PhoneHistory many(path);
    for (unsigned i = 0; i < 20; ++i) {
        assert(many.remember("A0:00:00:00:00:" + std::to_string(10 + i)));
    }
    assert(PhoneHistory(path).known().size() == 16);
    assert(PhoneHistory(path).known().front() == "A0:00:00:00:00:29");
}

static void selectionTest() {
    assert(phoneAddress("aa:bb:CC:DD:EE:ff") == other);
    assert(phoneAddress("AA:BB:CC:DD:EE:FG").empty());
    assert(phoneAddress("AA:BB:CC:DD:EE:FF/").empty());
    assert(phoneAddress("01:23:45:67:89").empty());
    assert(phoneAddressFromPath("/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF", "/org/bluez/hci0") == other);
    assert(phoneAddressFromPath("/org/bluez/hci1/dev_AA_BB_CC_DD_EE_FF", "/org/bluez/hci0").empty());
    PhoneRotation rotation(other);
    const std::vector<std::string> all{third, first, other}, known{first, other};
    assert(rotation.next({}, known).empty()); // not paired yet
    assert(rotation.next(all, known) == other);
    assert(rotation.next(all, known) == first);
    assert(rotation.next(all, known) == third);
    assert(rotation.next(all, known) == first);
    assert(rotation.next(all, known) == other);
    rotation.restart();
    assert(rotation.next(all, known) == first); // one-shot does not come back
    assert(rotation.next({other}, known) == other);
    rotation.restart();
    assert(rotation.next({third}, known) == third);
    assert(rotation.next({third, first}, known) == first);
    assert(rotation.next({first}, known) == first);
    PhoneRotation timing("");
    auto now = std::chrono::steady_clock::time_point{};
    for (auto delay : {2s, 4s, 8s, 16s, 20s, 20s}) {
        assert(timing.next({first}, {}) == first);
        assert(timing.deadline(now) == now + delay);
        now += delay;
    }
    timing.restart();
    assert(timing.next({first}, {}) == first);
    assert(timing.deadline(now) == now + 2s);
}


static void sessionTest(const std::string& path) {
    PhonePolicy policy(path, other);
    using Task = PhonePolicy::Task;
    const auto ignore = [](auto){ assert(false); };
    int pair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);

    policy.begin(1);
    assert(policy.wait().task == Task::Search);
    policy.request({first, other}, [](auto choice){ assert(choice == other); });
    auto worker = std::async(std::launch::async, [&]{ return policy.wait(); });
    assert(!policy.incoming(99, first, pair[0]));
    assert(policy.incoming(1, first, pair[0]));
    assert(worker.wait_for(500ms) == std::future_status::ready);
    auto action = worker.get();
    assert(action.task == Task::Launch && action.fd == pair[0]);
    assert(!policy.incoming(1, other, pair[1]));
    policy.request({other}, ignore);
    // Without accepted TCP no amount of history confirmation should write.
    policy.confirm(1);
    assert(access(path.c_str(), F_OK) != 0);

    policy.freeze();
    char byte;
    assert(fcntl(action.fd, F_SETFL, O_NONBLOCK) == 0);
    assert(read(action.fd, &byte, 1) == 0);
    policy.finish();
    assert(policy.wait().task == Task::Stop);
    assert(!policy.incoming(1, other, pair[1]));
    policy.request({other}, ignore);
    policy.confirm(2);
    assert(access(path.c_str(), F_OK) != 0);
    policy.confirm(1);
    assert(PhoneHistory(path).known() == std::vector<std::string>{first});
    close(pair[1]);

    // Multiple profiles before TCP are ambiguous. Never give either credit.
    policy.begin(2);
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    for (const auto& address : {other, third}) {
        assert(policy.incoming(2, address, dup(pair[0])));
        assert(policy.wait().task == Task::Launch);
        policy.finish();
    }
    policy.freeze();
    policy.confirm(2);
    assert(PhoneHistory(path).known() == std::vector<std::string>{first});

    // Stop wins even before the retry worker has started.
    policy.begin(3);
    const int pending = dup(pair[0]);
    assert(policy.incoming(3, other, pending));
    policy.freeze();
    assert(fcntl(pending, F_GETFD) == -1 && errno == EBADF);
    assert(policy.wait().task == Task::Stop);
    policy.confirm(3);
    assert(PhoneHistory(path).known() == std::vector<std::string>{first});
    close(pair[0]);
    close(pair[1]);

    policy.begin(4);
    policy.request({first}, [](auto choice){ assert(choice == first); });
    auto cancellation = std::async(std::launch::async, [&]{ return policy.wait(); });
    policy.freeze();
    assert(cancellation.wait_for(500ms) == std::future_status::ready);
    assert(cancellation.get().task == Task::Stop);

    // A profile may arrive while awaiting the managed-object snapshot. Its
    // disconnection cancels only its own pending callback.
    policy.begin(5);
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    assert(policy.incoming(5, third, pair[0]));
    policy.request({other}, ignore);
    policy.disconnect(other);
    assert(fcntl(pair[0], F_GETFD) != -1);
    policy.disconnect(third);
    assert(fcntl(pair[0], F_GETFD) == -1 && errno == EBADF);
    close(pair[1]);
    policy.request({other, first}, [](const auto& choice){ assert(choice == first); });
    policy.freeze();

    // A failed USB-first attempt may end before a worker ever starts.
    policy.begin(6);
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    assert(policy.incoming(6, first, pair[0]));
    policy.begin(7);
    assert(fcntl(pair[0], F_GETFD) == -1 && errno == EBADF);
    assert(policy.wait().task == Task::Search);
    close(pair[1]);
}

int main() {
    char tmp[] = "/tmp/aawg-phones-XXXXXX";
    assert(mkdtemp(tmp) != nullptr);
    historyTest(std::string(tmp) + "/history");
    selectionTest();
    sessionTest(std::string(tmp) + "/active");
    std::filesystem::remove_all(tmp);
    puts("Phone history and selection tests passed");
}
