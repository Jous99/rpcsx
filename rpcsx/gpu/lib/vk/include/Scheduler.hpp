#pragma once

#include "vk.hpp"
#include <chrono>
#include <source_location>

namespace vk {
// RPCSX_DEBUG_GPU_WAITS=1: every 5 s, print where the CPU blocked waiting on
// the GPU (Scheduler::wait call sites), how often and for how long.
bool gpuWaitProfileEnabled();
// RPCSX_GPU_SUBMIT_WAIT=1: Scheduler::submit() waits for the previous
// submission to complete before queueing the next one (old behaviour).
bool gpuSubmitWaitEnabled();
void gpuWaitProfileRecord(const std::source_location &location,
                          std::chrono::steady_clock::duration took);
} // namespace vk
#include <chrono>
#include <source_location>
#include <condition_variable>
#include <deque>
#include <map>
#include <functional>
#include <mutex>
#include <stop_token>
#include <thread>
#include <vector>
#include <vulkan/vulkan_core.h>

// vkQueueSubmit*/vkQueuePresentKHR need external synchronization per VkQueue.
// Several schedulers (and the flip path) share the device queue across
// threads, so every queue operation takes this lock.
inline std::mutex &getQueueSubmitMutex() {
  static std::mutex mutex;
  return mutex;
}

class Scheduler {
  vk::Semaphore mSemaphore = vk::Semaphore::Create();
  VkQueue mQueue;
  unsigned mQueueFamily;
  vk::CommandPool mCommandPool;
  vk::CommandBuffer mCommandBuffer;
  // Command buffers of submissions not yet known to be complete, with the
  // timeline value each one signals. vk::CommandBuffer never frees its handle,
  // so every submit used to leak one (~30 MB/s of host memory at the system
  // UI's submission rate); they are freed once the GPU has finished them.
  std::deque<std::pair<std::uint64_t, VkCommandBuffer>> mInFlightCommandBuffers;
  bool mIsEmpty = false;

  std::uint64_t mNextSignal = 1;
  std::mutex mTaskMutex;
  std::condition_variable mTaskCv;
  std::map<std::uint64_t, std::vector<std::move_only_function<void()>>> mTasks;
  std::vector<std::move_only_function<void()>> mAfterSubmitTasks;

  // std::jthread mThread = std::jthread{
  //     [this](std::stop_token stopToken) { schedulerEntry(stopToken); }};

public:
  Scheduler(VkQueue queue, unsigned queueFamilyIndex)
      : mQueue(queue), mQueueFamily(queueFamilyIndex) {
    mCommandPool = vk::CommandPool::Create(queueFamilyIndex);
    mCommandBuffer = mCommandPool.createOneTimeSubmitBuffer();
  }

  ~Scheduler() {
    // mThread.request_stop();
    // mTaskCv.notify_one();
  }

  unsigned getQueueFamily() const { return mQueueFamily; }
  VkQueue getQueue() const { return mQueue; }
  VkCommandBuffer getCommandBuffer() {
    mIsEmpty = false;
    return mCommandBuffer;
  }

  Scheduler &submit() {
    if (mIsEmpty) {
      return *this;
    }
    mIsEmpty = true;

    mCommandBuffer.end();

    VkSemaphoreSubmitInfo waitSemSubmitInfo = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = mSemaphore.getHandle(),
        .value = mNextSignal - 1,
        .stageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
    };

    VkSemaphoreSubmitInfo signalSemSubmitInfo = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = mSemaphore.getHandle(),
        .value = mNextSignal,
        .stageMask = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
    };

    VkCommandBufferSubmitInfo cmdBufferSubmitInfo{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
        .commandBuffer = mCommandBuffer,
    };

    VkSubmitInfo2 submitInfo{
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .waitSemaphoreInfoCount = mNextSignal != 1 ? 1u : 0u,
        .pWaitSemaphoreInfos = &waitSemSubmitInfo,
        .commandBufferInfoCount = 1,
        .pCommandBufferInfos = &cmdBufferSubmitInfo,
        .signalSemaphoreInfoCount = 1,
        .pSignalSemaphoreInfos = &signalSemSubmitInfo,
    };

    VkCommandBuffer submittedCommandBuffer = mCommandBuffer.getHandle();
    mCommandBuffer = mCommandPool.createOneTimeSubmitBuffer();

    if (vk::gpuSubmitWaitEnabled()) {
      // Legacy: block until the previous submission is complete.
      wait();
    }

    // Free the command buffers of submissions the GPU has finished. GPU-side
    // ordering does not need the CPU to wait: each submission waits on the
    // previous timeline value.
    {
      auto completed = mSemaphore.getCounterValue();
      while (!mInFlightCommandBuffers.empty() &&
             mInFlightCommandBuffers.front().first <= completed) {
        vkFreeCommandBuffers(vk::context->device, mCommandPool.getHandle(), 1,
                             &mInFlightCommandBuffers.front().second);
        mInFlightCommandBuffers.pop_front();
      }
    }
    mInFlightCommandBuffers.emplace_back(mNextSignal, submittedCommandBuffer);

    {
      std::lock_guard queueLock(getQueueSubmitMutex());
      VK_VERIFY(vkQueueSubmit2(mQueue, 1, &submitInfo, VK_NULL_HANDLE));
    }

    ++mNextSignal;

    // then([afterSubmit = std::move(mAfterSubmitTasks)] mutable {
    //   for (auto &&fn : afterSubmit) {
    //     std::move(fn)();
    //   }
    // });

    // mAfterSubmitTasks.clear();

    auto endIt = mTasks.upper_bound(mNextSignal - 1);

    if (mAfterSubmitTasks.empty() && endIt == mTasks.end()) {
      return *this;
    }

    auto afterSubmit = std::move(mAfterSubmitTasks);
    mAfterSubmitTasks.clear();

    wait();

    while (!afterSubmit.empty()) {
      auto task = std::move(afterSubmit.back());
      afterSubmit.pop_back();
      std::move(task)();
    }

    std::vector<std::move_only_function<void()>> taskList;

    for (auto it = mTasks.begin(); it != mTasks.end(); it = mTasks.erase(it)) {
      taskList.reserve(taskList.size() + it->second.size());
      for (auto &&fn : it->second) {
        taskList.push_back(std::move(fn));
      }
    }

    for (auto &&task : taskList) {
      std::move(task)();
    }

    return *this;
  }

  Scheduler &afterSubmit(std::move_only_function<void()> fn) {
    mAfterSubmitTasks.push_back(std::move(fn));
    return *this;
  }

  Scheduler &then(std::move_only_function<void()> fn) {
    // auto signalValue = mNextSignal++;
    // onComplete([this, signalValue, fn = std::move(fn)] mutable {
    //   mSemaphore.wait(signalValue - 1, UINT64_MAX);
    //   std::move(fn)();
    //   mSemaphore.signal(signalValue);
    // });
    wait();
    fn();
    return *this;
  }

  // Scheduler &onComplete(std::move_only_function<void()> fn) {
  //   std::unique_lock lock(mTaskMutex);
  //   mTasks[mNextSignal - 1].push_back(std::move(fn));
  //   mTaskCv.notify_one();
  //   return *this;
  // }

  std::uint64_t createExternalSubmit() { return mNextSignal++; }
  // Timeline value signaled by the most recent submit().
  std::uint64_t getLastSubmitValue() const { return mNextSignal - 1; }
  // Timeline value the commands being recorded now will signal.
  std::uint64_t getNextSubmitValue() const { return mNextSignal; }
  // Whether the GPU has finished the submission that signals `value`
  // (non-blocking).
  bool isComplete(std::uint64_t value) const {
    return mSemaphore.getCounterValue() >= value;
  }
  void wait(std::source_location location =
                std::source_location::current()) const {
    if (!vk::gpuWaitProfileEnabled()) {
      mSemaphore.wait(mNextSignal - 1, UINT64_MAX);
      return;
    }
    auto start = std::chrono::steady_clock::now();
    mSemaphore.wait(mNextSignal - 1, UINT64_MAX);
    vk::gpuWaitProfileRecord(location, std::chrono::steady_clock::now() - start);
  }

  VkSemaphore getSemaphoreHandle() const { return mSemaphore.getHandle(); }

private:
  void schedulerEntry(std::stop_token stopToken) {
    std::vector<std::move_only_function<void()>> taskList;
    while (!stopToken.stop_requested()) {
      std::this_thread::sleep_for(std::chrono::microseconds(10));

      {
        std::unique_lock lock(mTaskMutex);
        while (mTasks.empty()) {
          mTaskCv.wait(lock);

          if (stopToken.stop_requested()) {
            return;
          }
        }

        auto value = mSemaphore.getCounterValue();
        auto endIt = mTasks.upper_bound(value);

        for (auto it = mTasks.begin(); it != endIt; it = mTasks.erase(it)) {
          taskList.reserve(taskList.size() + it->second.size());
          for (auto &&fn : it->second) {
            taskList.push_back(std::move(fn));
          }
        }
      }

      for (auto &&task : taskList) {
        std::move(task)();
      }

      taskList.clear();
    }
  }
};
