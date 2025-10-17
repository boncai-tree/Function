#pragma once

#include <cstddef>
#include <memory>
#include <new>
#include <type_traits>

namespace ct {

class BadFunctionCall : public std::exception {
public:
  const char* what() const noexcept override {
    return "bad function call";
  }
};

namespace impl {
static constexpr size_t SMALL_SIZE = sizeof(void*);
static constexpr size_t SMALL_ALIGN = alignof(void*);

template <typename F>
struct IsSmallImpl {
  static constexpr bool value =
      (sizeof(F) <= SMALL_SIZE) && (alignof(F) <= SMALL_ALIGN) && std::is_nothrow_move_constructible_v<F>;
};

template <>
struct IsSmallImpl<void> {
  static constexpr bool value = true;
};

template <typename F>
inline constexpr bool is_small = IsSmallImpl<std::remove_cvref_t<F>>::value;

template <typename F>
void destroy_f(std::byte* storage) {
  if constexpr (is_small<F>) {
    std::launder(reinterpret_cast<F*>(storage))->~F();
  } else {
    delete *std::launder(reinterpret_cast<F**>(storage));
  }
}

inline void fake_destroy_f(std::byte* /* storage*/) {}

template <typename F, typename R, typename... CallArgs>
R call_f(std::byte* storage, CallArgs&&... args) {
  F* f_ptr = nullptr;
  if constexpr (is_small<F>) {
    f_ptr = std::launder(reinterpret_cast<F*>(storage));
  } else {
    f_ptr = *std::launder(reinterpret_cast<F**>(storage));
  }
  return (*f_ptr)(std::forward<CallArgs>(args)...);
}

template <typename R, typename... Args>
R fake_call_f(std::byte* /* storage*/, Args&&... /* args*/) {
  throw BadFunctionCall();
}

template <typename F>
void copy_f(const std::byte* storage, std::byte* dest) {
  if constexpr (is_small<F>) {
    new (dest) F(*std::launder(reinterpret_cast<const F*>(storage)));
  } else {
    new (dest) F*(new F(**std::launder(reinterpret_cast<F* const*>(storage))));
  }
}

inline void fake_copy_f(const std::byte* /*storage*/, std::byte* /*dest*/) {}

template <typename F>
void move_f(std::byte* storage, std::byte* dest) noexcept {
  if constexpr (is_small<F>) {
    new (dest) F(std::move(*std::launder(reinterpret_cast<F*>(storage))));
  } else {
    F* ptr = *std::launder(reinterpret_cast<F**>(storage));
    new (dest) F*(ptr);
    *std::launder(reinterpret_cast<F**>(storage)) = nullptr;
  }
}

inline void fake_move_f(std::byte* /* storage*/, std::byte* /* dest*/) noexcept {}

template <typename>
struct descriptors_t;

template <typename R, typename... Args>
struct descriptors_t<R(Args...)> {
  using DestroyT = void (*)(std::byte*);
  using CallT = R (*)(std::byte*, Args&&...);
  using CopyT = void (*)(const std::byte*, std::byte*);
  using MoveT = void (*)(std::byte*, std::byte*) noexcept;

  DestroyT destroy = nullptr;
  CopyT copy = nullptr;
  CallT call = nullptr;
  MoveT move = nullptr;
};

template <typename F, typename R, typename... Args>
inline constexpr descriptors_t<R(Args...)> instance =
    {.destroy = &destroy_f<F>, .copy = &copy_f<F>, .call = &call_f<F, R, Args...>, .move = &move_f<F>};

template <typename R, typename... Args>
inline constexpr descriptors_t<R(Args...)> fake_instance =
    {.destroy = &fake_destroy_f, .copy = &fake_copy_f, .call = &fake_call_f<R, Args...>, .move = &fake_move_f};

} // namespace impl

template <typename T>
struct Function;

template <typename R, typename... Args>
struct Function<R(Args...)> {
  using FT = R(Args...);

  Function() noexcept
      : descriptors(&impl::fake_instance<R, Args...>) {}

  ~Function() {
    descriptors->destroy(buff);
  }

  Function(Function&& other) noexcept
      : descriptors(other.descriptors) {
    descriptors->move(other.buff, buff);
    descriptors->destroy(other.buff);
    other.descriptors = &impl::fake_instance<R, Args...>;
  }

  Function(const Function& other)
      : descriptors(other.descriptors) {
    descriptors->copy(other.buff, buff);
  }

  Function(Function& other)
      : descriptors(other.descriptors) {
    descriptors->copy(other.buff, buff);
  }

  template <typename FF>
  Function(FF&& func)
      : descriptors(&impl::instance<std::remove_cvref_t<FF>, R, Args...>) {
    using F = std::remove_cvref_t<FF>;
    if constexpr (impl::is_small<F>) {
      new (buff) F(std::forward<FF>(func));
    } else {
      new (buff) F*(new F(std::forward<FF>(func)));
    }
  }

  Function& operator=(const Function& other) {
    if (this == &other) {
      return *this;
    }
    alignas(impl::SMALL_ALIGN) std::byte local_buff[impl::SMALL_SIZE];
    other.descriptors->copy(other.buff, local_buff);
    descriptors->destroy(buff);
    descriptors = other.descriptors;
    descriptors->move(local_buff, buff);
    descriptors->destroy(local_buff);
    return *this;
  }

  Function& operator=(Function&& other) noexcept {
    if (this == &other) {
      return *this;
    }
    descriptors->destroy(buff);
    descriptors = other.descriptors;
    descriptors->move(other.buff, buff);
    descriptors->destroy(other.buff);
    other.descriptors = &impl::fake_instance<R, Args...>;
    return *this;
  }

  explicit operator bool() const noexcept {
    return descriptors != &impl::fake_instance<R, Args...>;
  }

  R operator()(Args... args) const {
    if (!*this) {
      throw BadFunctionCall();
    }
    return descriptors->call(const_cast<std::byte*>(buff), std::forward<Args>(args)...);
  }

  template <typename T>
  T* target() noexcept
    requires std::is_invocable_v<T>
  {
    if (descriptors != &impl::instance<T, R, Args...>) {
      return nullptr;
    }
    T* f_ptr = nullptr;
    if constexpr (impl::is_small<T>) {
      f_ptr = std::launder(reinterpret_cast<T*>(buff));
    } else {
      f_ptr = *std::launder(reinterpret_cast<T**>(buff));
    }
    return f_ptr;
  }

  template <typename T>
  const T* target() const noexcept
    requires std::is_invocable_v<T>
  {
    if (descriptors != &impl::instance<T, R, Args...>) {
      return nullptr;
    }
    const T* f_ptr = nullptr;
    if constexpr (impl::is_small<T>) {
      f_ptr = std::launder(reinterpret_cast<const T*>(buff));
    } else {
      f_ptr = std::launder(*reinterpret_cast<const T* const*>(buff));
    }
    return f_ptr;
  }

  template <typename T>
  void* target() const noexcept {
    return nullptr;
  }

private:
  alignas(impl::SMALL_ALIGN) std::byte buff[impl::SMALL_SIZE];
  const impl::descriptors_t<R(Args...)>* descriptors;
};

} // namespace ct
