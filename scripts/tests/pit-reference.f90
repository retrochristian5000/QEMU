! SPDX-License-Identifier: GPL-2.0-or-later
! Independent absolute-tick reference for the binary PIT timing model.
program pit_reference
  use iso_fortran_env, only: int64, iostat_end
  implicit none
  integer, parameter :: wide = selected_int_kind(38)
  integer(wide), parameter :: hz = 1193182_wide, ns = 1000000000_wide
  integer :: mode, reload, gate, status, level
  integer(int64) :: epoch, now, deadline
  integer(wide) :: tick, period, cycle, edge, absolute

  do
    read (*, *, iostat=status) mode, reload, gate, epoch, now
    if (status == iostat_end) exit
    if (status /= 0) stop 1
    if (mode >= 6) mode = mode - 4
    period = int(reload, wide)
    if (period == 0) period = 65536_wide
    tick = max(0_wide, int(now, wide) - int(epoch, wide)) * hz / ns
    edge = -1_wide
    level = 1
    select case (mode)
    case (0, 1)
      if (tick < period) then
        level = 0
        edge = period
      end if
    case (2, 3)
      if (gate /= 0 .and. period > 1) then
        cycle = (tick / period) * period
        if (mode == 2) then
          edge = cycle + period - 1
        else
          edge = cycle + (period + 1) / 2
        end if
        if (tick >= edge) then
          level = 0
          edge = cycle + period
        end if
      end if
    case (4, 5)
      if (tick < period) then
        edge = period
      else if (tick == period) then
        level = 0
        edge = period + 1
      end if
    case default
      stop 2
    end select
    deadline = -1_int64
    if (edge >= 0) then
      absolute = int(epoch, wide) + (edge * ns + hz - 1) / hz
      if (absolute <= int(huge(now), wide)) deadline = int(absolute, int64)
    end if
    write (*, '(I0,1X,I0)') level, deadline
  end do
end program pit_reference
