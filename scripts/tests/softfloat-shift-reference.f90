! SPDX-License-Identifier: GPL-2.0-or-later
! Independent bit-by-bit oracle for 128-bit significand shifts.
program softfloat_shift_reference
  use iso_fortran_env, only: iostat_end
  implicit none
  integer, parameter :: wide = selected_int_kind(38)
  integer(wide) :: hi, lo, x, result
  integer :: op, count, status, bit, dest
  logical :: sticky
  do
    read (*, '(I1,1X,I10,1X,Z16,1X,Z16)', iostat=status) op, count, hi, lo
    if (status == iostat_end) exit
    if (status /= 0 .or. count < 0 .or. op < 0 .or. op > 2) stop 1
    x = ior(shiftl(hi, 64), lo)
    result = 0_wide
    sticky = .false.
    do bit = 0, 127
      if (.not. btest(x, bit)) cycle
      if (op == 0) then
        if (count <= 127 - bit) result = ibset(result, bit + count)
      else
        dest = bit - count
        if (dest >= 0) then
          result = ibset(result, dest)
        else
          sticky = .true.
        end if
      end if
    end do
    if (op == 2 .and. sticky) result = ibset(result, 0)
    write (*, '(Z32.32)') result
  end do
end program softfloat_shift_reference
