! SPDX-License-Identifier: GPL-2.0-or-later
! Wide-integer reference for TCG constant division and remainder.
! Invalid TCG inputs use the optimizer's arbitrary nontrapping values.
program tcg_divrem_reference
  use iso_fortran_env, only: iostat_end
  implicit none
  integer, parameter :: wide = selected_int_kind(38)
  integer(wide), parameter :: wrap64 = 2_wide**64
  integer :: bits, op, status
  integer(wide) :: x, y, a, b, modulus, half, result
  do
    read (*, *, iostat=status) bits, op, x, y
    if (status == iostat_end) exit
    if (status /= 0) stop 1
    modulus = 2_wide**bits
    half = modulus / 2
    a = modulo(x, modulus)
    b = modulo(y, modulus)
    if (op == 0 .or. op == 2) then
      if (a >= half) a = a - modulus
      if (b >= half) b = b - modulus
    end if
    if (b == 0) b = 1
    if (op < 2) then
      result = a / b
    else
      result = mod(a, b)
    end if
    result = modulo(result, modulus)
    if (bits == 32 .and. result >= half) result = result - modulus
    write (*, '(I0)') modulo(result, wrap64)
  end do
end program tcg_divrem_reference
