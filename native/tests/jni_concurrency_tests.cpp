// Exercise the real registry, routing gate and motion filter, not a second
// implementation of their locking protocol. JNI calls use no JVM in this test.
#include "../src/jni.cpp"
#include <chrono>
#include <future>
#include <iostream>
#include <thread>

using namespace std::chrono_literals;
static void check(bool value, const char *message) {
  if (!value) throw std::runtime_error(message);
}
int main() {
  const auto id=Java_com_atlas_nativeapp_NativeCore_create(nullptr,nullptr);
  std::promise<void> locked, release;
  auto released=release.get_future();
  std::thread routing([&] {
    std::lock_guard<std::mutex> busy(gate);
    locked.set_value();
    released.wait();
  });
  locked.get_future().wait();
  auto filter=std::async(std::launch::async,[&] {
    auto leased=leaseEngine(id);
    for (int i=0;i<100;++i) {
      auto motion=filterMotion(*leased,{{38.7+i*0.00001,-9.1},5.,100.+i,1.1,0.});
      check(std::isfinite(motion.speed),"Motion result must remain finite");
    }
  });
  auto search=std::async(std::launch::async,[&] {
    auto leased=leaseEngine(id);
    std::lock_guard<std::mutex> searchLock(leased->searchGate);
    check(!leased->search,"Fresh engine unexpectedly has a search index");
  });
  const bool independent=filter.wait_for(1s)==std::future_status::ready;
  const bool searchIndependent=search.wait_for(1s)==std::future_status::ready;
  release.set_value(); routing.join(); filter.get(); search.get();
  check(searchIndependent,"Search waited for the graph/routing gate");
  check(independent,"GPS filter waited for the graph/routing gate");
  auto lease=leaseEngine(id);
  std::weak_ptr<Engine> lifetime=lease;
  Java_com_atlas_nativeapp_NativeCore_destroy(nullptr,nullptr,id);
  check(!lifetime.expired(),"Destroy invalidated an in-flight GPS lease");
  bool closed=false;
  try {leaseEngine(id);}catch(const std::runtime_error&){closed=true;}
  check(closed,"Closed engines must reject new operations");
  filterMotion(*lease,{{38.701,-9.1},5.,201.,0.,std::nullopt});
  lease.reset();
  check(lifetime.expired(),"Engine leaked after the final GPS lease");
  std::cout << "JNI: 100 GPS filters completed while routing gate was held; close/lease lifetime passed\n";
}
