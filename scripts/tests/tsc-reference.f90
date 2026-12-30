! SPDX-License-Identifier: GPL-2.0-or-later
! Independent wide-integer oracle for the x86 TCG TSC and RDTSC.
program tsc_reference
  use iso_fortran_env, only: int64, iostat_end
  implicit none
  integer, parameter :: wide = selected_int_kind(38)
  integer(wide), parameter :: wrap = 2_wide**64, word = 2_wide**32
  integer(int64) :: now, khz, elapsed
  integer(wide) :: offset, counter, value
  integer :: tcg, status

  do
    read (*, *, iostat=status) tcg, now, khz, elapsed, offset
    if (status == iostat_end) exit
    if (status /= 0) stop 1
    if (tcg /= 0 .and. khz > 0) then
      counter = int(max(now, 0_int64), wide) * int(khz, wide) / 1000000_wide
    else
      counter = int(elapsed, wide)
    end if
    counter = modulo(counter, wrap)
    value = modulo(counter + offset, wrap)
    write (*, '(I0,1X,I0,1X,I0)') counter, modulo(value, word), value / word
  end do
end program tsc_reference
