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

template <typename To, typename From>
To launder_cast(From* ptr) noexcept {
  return std::launder(reinterpret_cast<To>(ptr));
}

template <typename F, typename BytePtr>
constexpr auto get_pointer(BytePtr storage) noexcept {
  using PtrT = std::conditional_t<std::is_const_v<std::remove_pointer_t<BytePtr>>, const F*, F*>;

  if constexpr (is_small<F>) {
    return launder_cast<PtrT>(storage);
  } else {
    return *launder_cast<const PtrT*>(storage);
  }
}

template <typename F, bool isSmall = is_small<F>>
struct functions;

template <typename F> // small
struct functions<F, true> {
  static void destroy_f(std::byte* storage) {
    launder_cast<F*>(storage)->~F();
  }

  template <typename R, typename... CallArgs>
  static R call_f(std::byte* storage, CallArgs&&... args) {
    F* f_ptr = get_pointer<F>(storage);
    return (*f_ptr)(std::forward<CallArgs>(args)...);
  }

  static void copy_f(const std::byte* storage, std::byte* dest) {
    new (dest) F(*launder_cast<const F*>(storage));
  }

  static void move_f(std::byte* storage, std::byte* dest) noexcept {
    new (dest) F(std::move(*launder_cast<F*>(storage)));
  }
};

template <typename F> // big
struct functions<F, false> {
  static void destroy_f(std::byte* storage) {
    delete *launder_cast<F**>(storage);
  }

  template <typename R, typename... CallArgs>
  static R call_f(std::byte* storage, CallArgs&&... args) {
    F* f_ptr = get_pointer<F>(storage);
    return (*f_ptr)(std::forward<CallArgs>(args)...);
  }

  static void copy_f(const std::byte* storage, std::byte* dest) {
    new (dest) F*(new F(**launder_cast<F* const*>(storage)));
  }

  static void move_f(std::byte* storage, std::byte* dest) noexcept {
    F* ptr = *launder_cast<F**>(storage);
    new (dest) F*(ptr);
    *launder_cast<F**>(storage) = nullptr;
  }
};

struct fake_functions { // fake

  static void destroy_f(std::byte* /* storage*/) {}

  template <typename R, typename... Args>
  static R call_f(std::byte* /* storage*/, Args&&... /* args*/) {
    throw BadFunctionCall();
  }

  static void copy_f(const std::byte* /*storage*/, std::byte* /*dest*/) {}

  static void move_f(std::byte* /* storage*/, std::byte* /* dest*/) noexcept {}
};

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
inline constexpr descriptors_t<R(Args...)> instance = {
    .destroy = &functions<F>::destroy_f,
    .copy = &functions<F>::copy_f,
    .call = &functions<F>::template call_f<R, Args...>,
    .move = &functions<F>::move_f
};

template <typename R, typename... Args>
inline constexpr descriptors_t<R(Args...)> fake_instance = {
    .destroy = &fake_functions::destroy_f,
    .copy = &fake_functions::copy_f,
    .call = &fake_functions::call_f<R, Args...>,
    .move = &fake_functions::move_f
};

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

  template <typename FF>
  Function(FF&& func)
    requires (!std::is_same_v<Function, std::remove_cvref_t<FF>>)
      : descriptors(&impl::instance<std::remove_cvref_t<FF>, R, Args...>) {
    using F = std::remove_cvref_t<FF>;
    if constexpr (impl::is_small<F>) {
      new (buff) F(std::forward<FF>(func));
    } else {
      new (buff) F*(new F(std::forward<FF>(func)));
    }
  }

  Function& operator=(const Function& other) {
    if (this != &other) {
      *this = Function(other);
    }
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
    return descriptors->call(const_cast<std::byte*>(buff), std::forward<Args>(args)...);
  }

  template <typename T>
  T* target() noexcept
    requires std::is_invocable_v<T>
  {
    return get_target_impl<T>(*this);
  }

  template <typename T>
  const T* target() const noexcept
    requires std::is_invocable_v<T>
  {
    return get_target_impl<T>(*this);
  }

  template <typename T>
  void* target() const noexcept {
    return nullptr;
  }

private:
  template <typename T, typename Self>
  static auto get_target_impl(Self& self) noexcept -> std::conditional_t<std::is_const_v<Self>, const T*, T*> {
    if (self.descriptors != &impl::instance<T, R, Args...>) {
      return nullptr;
    }
    return impl::get_pointer<T>(self.buff);
  }

  alignas(impl::SMALL_ALIGN) std::byte buff[impl::SMALL_SIZE];
  const impl::descriptors_t<R(Args...)>* descriptors;
};

} // namespace ct
