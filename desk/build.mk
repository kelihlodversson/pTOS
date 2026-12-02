#
# desk/build.mk - objects making up the EmuDesk desktop
#

# Objects linked into the standalone desktop.
desk-objs := deskmain.o gembind.o deskact.o deskapp.o deskdir.o deskfpd.o \
	     deskfun.o deskglob.o deskinf.o deskins.o deskobj.o deskpro.o \
	     deskrez.o deskrsrc.o desksupp.o deskwin.o desk_rsc.o icons.o

# Common desktop code and userspace support linked after the dynamic CRT.
desk-prog-y := $(desk-objs) deskrt.o deskuser.o gemlayout.o desklibaes.o deskrefresh.o
desk-prog-y += intmath.o langs.o nls.o miscutil.o gemdos.o optimize.o rectfunc.o version.o
