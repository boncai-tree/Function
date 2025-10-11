#pragma once

namespace ct {

class BadFunctionCall {};

template <typename F>
class Function;

template <typename R, typename... Args>
class Function<R(Args...)> {
public:
  Function() noexcept;

  template <typename F>
  Function(F func);

  Function(const Function& other);
  Function(Function&& other) noexcept;

  Function& operator=(const Function& other);
  Function& operator=(Function&& other) noexcept;

  ~Function();

  explicit operator bool() const noexcept;

  R operator()(Args... args) const;

  template <typename T>
  T* target() noexcept;

  template <typename T>
  const T* target() const noexcept;
};

} // namespace ct
