/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_BASE_THREAD_OBJECT_H_
#define XENIA_BASE_THREAD_OBJECT_H_

namespace xe {

#if defined(__MINGW32__)
struct ThreadObjectNode {
  void (*destroy)(ThreadObjectNode* node);
  ThreadObjectNode* next;
};
// Has |node| destroyed when the calling thread ends.
void RegisterThreadObject(ThreadObjectNode* node);
#endif

// A thread's own T, made when first asked for and destroyed with the thread.
//
// For whatever has a destructor, in place of thread_local. When the process
// ends, MinGW's runtime goes through the main thread's list of thread_local
// destructors twice, the second time after it freed the list and the objects.
// Nothing is put on that list here, and at the end of the process nothing is
// destroyed.
template <typename T>
T& ThreadObject() {
#if defined(__MINGW32__)
  struct Node : ThreadObjectNode {
    T object;
  };
  static thread_local Node* node = nullptr;
  if (!node) {
    node = new Node();
    node->destroy = [](ThreadObjectNode* old) {
      node = nullptr;
      delete static_cast<Node*>(old);
    };
    RegisterThreadObject(node);
  }
  return node->object;
#else
  static thread_local T object;
  return object;
#endif
}

}  // namespace xe

#endif  // XENIA_BASE_THREAD_OBJECT_H_
