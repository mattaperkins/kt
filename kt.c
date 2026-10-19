/*
 *	KAOS term
 *
 *	Terminal communication program similar to tip, cu.
 *
 *	Synopsis:
 *		kt <device>
 *
 *	Tries DEV, /dev/DEV, /dev/ttyDEV in that order.
 */

#define _DEFAULT_SOURCE
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#define _POSIX_C_SOURCE 200809L

#include		<ctype.h>
#include		<errno.h>
#include		<fcntl.h>
#include		<signal.h>
#include		<stdarg.h>
#include		<stdio.h>
#include		<stdlib.h>
#include		<string.h>
#include		<sys/types.h>
#include		<sys/wait.h>
#include		<termios.h>
#include		<unistd.h>


#define UUCPLOCK	"/tmp/LCK.."

static int		Terminal;
static char		TerminalName[256];
static char		LockName[256];
static pid_t		Pid;
static struct termios	SavedTs;
static const char	*MyName;
static int		Escape = '\1';		/* Escape is ^A by default */
static speed_t		Speed = B9600;
static tcflag_t		Size = CS8;
static tcflag_t		Parity;
static tcflag_t		Stops;

enum flow_mode {
	FLOW_NONE,
	FLOW_SOFTWARE,
#ifdef CRTSCTS
	FLOW_HARDWARE,
#endif
};

static enum flow_mode	Flow = FLOW_SOFTWARE;
static int		Fast = 1;


/**********************************************************************/


static void
UUCPunlock(void)
{
	if (LockName[0])
		(void)unlink(LockName);
}


_Noreturn static void
Error(int flag, const char *msg, ...)
{
	int			saved_errno = errno;
	va_list			args;


	(void)fprintf(stderr, "%s: ", MyName);
	va_start(args, msg);
	(void)vfprintf(stderr, msg, args);
	va_end(args);
	(void)fprintf(stderr, "\n");
	if (flag)
	{
		errno = saved_errno;
		perror(MyName);
	}
	UUCPunlock();
	exit(1);
}


static void
WriteAll(int fd, const void *buffer, size_t length)
{
	const char		*next = buffer;


	while (length > 0)
	{
		ssize_t count = write(fd, next, length);

		if (count < 0)
		{
			if (errno == EINTR)
				continue;
			Error(1, "write failed");
		}
		if (count == 0)
			Error(0, "write made no progress");
		next += count;
		length -= (size_t)count;
	}
}


static int
UUCPlock(void)
{
	int			fd;
	FILE *			FD;
	long			pid;
	char *			cp;


	if ((cp = strrchr(TerminalName, '/')) != NULL)
		cp++;
	else
		cp = TerminalName;

	if (snprintf(LockName, sizeof LockName, "%s%s", UUCPLOCK, cp)
	    >= (int)sizeof LockName)
		Error(0, "Device name is too long");
	cp = LockName +  strlen(LockName) - 1;
	if (isupper((unsigned char)*cp))
		*cp = (char)tolower((unsigned char)*cp);

	if ((fd = open(LockName, O_RDWR|O_CREAT|O_EXCL, 0644)) >= 0)
	{
		FD = fdopen(fd, "w");
		if (FD == NULL)
		{
			int saved_errno = errno;

			(void)close(fd);
			errno = saved_errno;
			Error(1, "Can't open UUCP lock stream");
		}
	}
	else
	{
		if (errno != EEXIST)
			Error(1, "Can't create UUCP lock file");

		if ((FD = fopen(LockName, "r+")) == NULL)
		{
			LockName[0] = '\0';
			Error(1, "Can't open UUCP lock file");
		}

		pid = -1;
		if (fscanf(FD, "%ld", &pid) < 1 || pid <= 0)
		{
			LockName[0] = '\0';
			Error(0, "Can't read UUCP lock file");
		}

		if (kill((pid_t)pid, 0) == 0 || errno != ESRCH)
		{
			LockName[0] = '\0';
			(void)fclose(FD);	/* process is still running */
			return 0;
		}

		if (fseek(FD, 0L, 0) != 0)
		{
			LockName[0] = '\0';
			Error(1, "Can't seek UUCP lock file");
		}
	}

	pid = (long)getpid();
	(void)fprintf(FD, "%10ld\n", pid);
	(void)fclose(FD);

	return 1;
}


static char
ReadChar(void)
{
	char			c;
	ssize_t			count;


	do {
		count = read(STDIN_FILENO, &c, 1);
	} while (count < 0 && errno == EINTR);
	if (count < 0)
		Error(1, "Local read failed");
	if (count == 0)
		Error(0, "End of input");

	return c;
}


static void
xprintf(const char *fmt, ...)
{
	char			xxx[1024];
	int			length;
	va_list			args;


	va_start(args, fmt);
	length = vsnprintf(xxx, sizeof xxx, fmt, args);
	va_end(args);
	if (length < 0)
		Error(1, "Formatting output failed");
	if ((size_t)length >= sizeof xxx)
		length = (int)sizeof xxx - 1;
	WriteAll(STDOUT_FILENO, xxx, (size_t)length);
}


/*
 *	Run a command.  If 'flag' is set, setup stdin and stdout
 *	of the new process to be the terminal.  If 'cmd' is nil
 *	run an interactive shell.
 */
static void
System(int flag, const char *cmd)
{
	pid_t			pid;
	pid_t			x;
	const char *		shell;
	const char *		shellname;


	switch (pid = fork())
	{
	case -1:
		Error(1, "Can't fork");

	default:
		do {
			x = waitpid(pid, NULL, 0);
		} while (x < 0 && errno == EINTR);
		if (x < 0)
			Error(1, "Can't wait for child process");
		return;

	case 0:
		if (flag)
		{
			if (dup2(Terminal, STDIN_FILENO) < 0
			    || dup2(Terminal, STDOUT_FILENO) < 0)
			{
				perror("dup2");
				_exit(127);
			}
		}

		if (setuid(getuid()) < 0)
		{
			perror("setuid");
			_exit(127);
		}
		(void)signal(SIGINT, SIG_DFL);
		(void)signal(SIGQUIT, SIG_DFL);

		if (!(shell = getenv("SHELL")))
			shell = "/bin/sh";

		if ((shellname = strrchr(shell, '/')) != NULL)
			shellname++;
		else
			shellname = shell;

		if (cmd)
			(void)execl(shell, shellname, "-c", cmd, (char *)0);
		else
			(void)execl(shell, shellname, "-i", (char *)0);

		perror("exec");
		_exit(127);
	}
}


static void
OpenNamedDev(const char *name)
{
	Terminal = open(name, O_RDWR | O_NOCTTY | O_NONBLOCK);
	if (Terminal < 0)
		return;

	if (snprintf(TerminalName, sizeof TerminalName, "%s", name)
	    >= (int)sizeof TerminalName)
		Error(0, "Device name is too long");
}


static void
OpenDev(const char *name)
{
	char			xx[256];


	/*
	 * A name containing a slash is already a path.  In particular, do not
	 * turn /dev/ttyS0 into /dev/tty/dev/ttyS0 after an open error.
	 */
	if (strchr(name, '/') != NULL)
	{
		OpenNamedDev(name);
		if (Terminal >= 0)
			return;
		if (errno == ENOENT || errno == ENOTDIR)
			Error(0, "No such device: %s", name);
		Error(1, "Can't open %s", name);
	}

	OpenNamedDev(name);
	if (Terminal >= 0)
		return;
	if (errno != ENOENT)
		Error(1, "Can't open %s", name);

	if (snprintf(xx, sizeof xx, "/dev/%s", name) >= (int)sizeof xx)
		Error(0, "Device name is too long");

	OpenNamedDev(xx);
	if (Terminal >= 0)
		return;
	if (errno != ENOENT)
		Error(1, "Can't open %s", xx);

	if (strncmp(name, "tty", 3) != 0)
	{
		if (snprintf(xx, sizeof xx, "/dev/tty%s", name) >= (int)sizeof xx)
			Error(0, "Device name is too long");

		OpenNamedDev(xx);
		if (Terminal >= 0)
			return;
		if (errno != ENOENT)
			Error(1, "Can't open %s", xx);
	}

	Error(0, "No such device: %s", xx);
}


static void
IoctlDev(void)
{
	struct termios		ts;
	int			flags;


	if (tcgetattr(Terminal, &ts) < 0)
		Error(1, "tcgetattr failed on device");

	ts.c_iflag = IGNBRK | IGNPAR;
	if (Flow == FLOW_SOFTWARE)
		ts.c_iflag |= IXON | IXOFF;
	ts.c_oflag = 0;
	ts.c_cflag = CREAD | CLOCAL | Size | Parity | Stops;
#ifdef CRTSCTS
	if (Flow == FLOW_HARDWARE)
		ts.c_cflag |= CRTSCTS;
	else
		ts.c_cflag &= ~CRTSCTS;
#endif
	ts.c_lflag = 0;
	ts.c_cc[VMIN] = 0;
	ts.c_cc[VTIME] = 1;
	if (cfsetispeed(&ts, Speed) < 0 || cfsetospeed(&ts, Speed) < 0)
		Error(1, "Unable to set device speed");

	if (tcsetattr(Terminal, TCSANOW, &ts) < 0)
		Error(1, "tcsetattr failed on device");

	flags = fcntl(Terminal, F_GETFL);
	if (flags < 0 || fcntl(Terminal, F_SETFL, flags & ~O_NONBLOCK) < 0)
		Error(1, "Unable to make device blocking");
}


static void
IoctlLocal(void)
{
	struct termios		ts;

	
	if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO))
		Error(0, "Standard input and output must be a tty");

	if (tcgetattr(STDIN_FILENO, &ts) < 0)
		Error(1, "tcgetattr failed on standard input");

	SavedTs = ts;

	ts.c_iflag &= ~(INLCR | ICRNL);
	ts.c_oflag &= ~OPOST;
	ts.c_lflag &= ~(ISIG | ICANON | ECHO);
	ts.c_cc[VMIN] = 1;
	ts.c_cc[VTIME] = 0;

	if (tcsetattr(STDIN_FILENO, TCSANOW, &ts) < 0)
		Error(1, "tcsetattr failed on standard input");
}


static void
FixLocal(void)
{
	(void)tcsetattr(STDIN_FILENO, TCSANOW, &SavedTs);
}


_Noreturn static void
Receive(void)
{
	char			buf[128];
	ssize_t			cnt;


	for (;;)
	{
		if ((cnt = read(Terminal, buf, (Fast ? sizeof buf : 1))) < 0)
		{
			if (errno == EINTR)
				continue;
			Error(1, "read on device failed");
		}
		if (cnt > 0)
			WriteAll(STDOUT_FILENO, buf, (size_t)cnt);
	}
}


static void
StartChild(void)
{
	switch (Pid = fork())
	{
	case -1:
		Error(1, "Fork failed");

	case 0:
		(void)signal(SIGUSR1, SIG_DFL);	/* Just in-case */
		Receive();
	}
}


static void
KillChild(void)
{
	if (kill(Pid, SIGUSR1) < 0 && errno != ESRCH)
		Error(1, "Unable to stop receiver");

	while (waitpid(Pid, NULL, 0) < 0 && errno == EINTR)
		;
}


_Noreturn static void
DoExit(void)
{
	KillChild();
	xprintf("\r\n");

	FixLocal();

	UUCPunlock();

	exit(0);
}


static void
PutMenu(const char *fmt, ...)
{
	int			j;
	char			menu[1024];
	va_list			args;


	xprintf("\r");
	for (j = 0; j < 79; j++)
		xprintf(" ");
	xprintf("\r");
	va_start(args, fmt);
	(void)vsnprintf(menu, sizeof menu, fmt, args);
	va_end(args);
	xprintf("%s", menu);
}


static void
ReceiveFile(void)
{
	FixLocal();
	KillChild();

	System(1, "rz");

	(void)sleep(2);

	IoctlDev();
	IoctlLocal();
	StartChild();
}


static void
SendFile(void)
{
	char			xx[256];
	char			name[256];


	KillChild();
	FixLocal();

	name[0] = '\0';
	PutMenu("Filename?  ");
	if (fgets(name, sizeof name, stdin) == NULL)
		name[0] = '\0';
	else
		name[strcspn(name, "\r\n")] = '\0';
	if (name[0] != '\0')
	{
		if (snprintf(xx, sizeof xx, "sx %s", name) >= (int)sizeof xx)
			Error(0, "Filename is too long");
		System(1, xx);
	}

	IoctlDev();
	IoctlLocal();
	StartChild();
}


static void
ParamsMenu(void)
{
	const char *		speed = "unknown";
	const char *		size;
	const char *		parity = "unknown";
	const char *		stops;
	const char *		flow = "unknown";


	for (;;)
	{
		switch (Speed)
		{
			case B300:		speed = "300";		break;
			case B1200:		speed = "1200";		break;
			case B2400:		speed = "2400";		break;
			case B4800:		speed = "4800";		break;
			case B9600:		speed = "9600";		break;
			case B19200:		speed = "19200";	break;
			case B38400:		speed = "38400";	break;
			case B115200:		speed = "115200";	break;
		}
		size = ((Size == CS7) ? "7-bit" : "8-bit");
		switch (Parity)
		{
		case 0:			parity = "none";	break;
		case PARENB:		parity = "even";	break;
		case PARENB|PARODD:	parity = "odd";		break;
		}
		stops = ((Stops == CSTOPB) ? "2 bits" : "1 bit");
		switch (Flow)
		{
		case FLOW_NONE:		flow = "none";		break;
		case FLOW_SOFTWARE:	flow = "XON/XOFF";	break;
#ifdef CRTSCTS
		case FLOW_HARDWARE:	flow = "RTS/CTS";	break;
#endif
		}

		PutMenu("Speed(%s), Charsize(%s), Parity(%s), stopBits(%s), Flow(%s)?",
					speed, size, parity, stops, flow);

		switch (ReadChar())
		{
		case 's':
		case 'S':
			switch (Speed)
			{
				case B300:	Speed = B1200;	break;
				case B1200:	Speed = B2400;	break;
				case B2400:	Speed = B4800;	break;
				case B4800:	Speed = B9600;	break;
				case B9600:	Speed = B19200;	break;
				case B19200:	Speed = B38400;	break;
				case B38400:	Speed = B115200;	break;
				case B115200:	Speed = B300;	break;
			}
			break;

		case 'c':
		case 'C':
			switch (Size)
			{
			case CS7:	Size = CS8;	break;
			case CS8:	Size = CS7;	break;
			}
			break;

		case 'p':
		case 'P':
			switch (Parity)
			{
			case 0:		Parity = PARENB;		break;
			case PARENB:	Parity = PARENB | PARODD;	break;
			case PARENB|PARODD:	Parity = 0;		break;
			}
			break;

		case 'b':
		case 'B':
			switch (Stops)
			{
			case 0:		Stops = CSTOPB;		break;
			case CSTOPB:	Stops = 0;		break;
			}
			break;

		case 'f':
		case 'F':
			switch (Flow)
			{
			case FLOW_NONE:		Flow = FLOW_SOFTWARE;	break;
#ifdef CRTSCTS
			case FLOW_SOFTWARE:	Flow = FLOW_HARDWARE;	break;
			case FLOW_HARDWARE:	Flow = FLOW_NONE;	break;
#else
			case FLOW_SOFTWARE:	Flow = FLOW_NONE;	break;
#endif
			}
			break;

		case '\n':
		case '\r':
			PutMenu("");
			xprintf("\r");
			return;
		}

		IoctlDev();
	}
}




static void
MainMenu(void)
{
	for (;;)
	{
		PutMenu("eXit, Break, Port params, sHell, Send, Rcv ?");

		switch (ReadChar())
		{
		case 's':
		case 'S':
			SendFile();
			PutMenu("Done.");
			xprintf("\r\n");
			return;

		case 'r':
		case 'R':
			ReceiveFile();
			PutMenu("Done.");
			xprintf("\r\n");
			return;

		case 'X':
		case 'x':
			PutMenu("Exit.");
			DoExit();

		case 'b':
		case 'B':
			(void)tcsendbreak(Terminal, 0);
			/* Fall through. */

		case '\n':
		case '\r':
			PutMenu("");
			xprintf("\r");
			return;

		case 'p':
		case 'P':
			ParamsMenu();
			return;

		case 'H':
		case 'h':
		case '!':
			PutMenu("Shell.");
			xprintf("\r\n");

			FixLocal();

			System(0, (char *)0);

			IoctlLocal();

			xprintf("\r\nOnline.\r\n");
			break;
		}
	}
}


_Noreturn static void
Transmit(void)
{
	char			c;


	for (;;)
	{
		c = ReadChar();

		if (c == Escape)	/* Menu escape */
			MainMenu();
		else
			WriteAll(Terminal, &c, 1);
	}
}


int
main(int argc, char **argv)
{
	MyName = *argv++;
	argc--;

	if (argc > 0 && **argv == '^')
	{
		Escape = (*argv)[1] & 0x1f;
		argv++;
		argc--;
	}

	if (argc > 0 && **argv == '-')
	{
		Escape = (int)-strtol(*argv, NULL, 0);
		argv++;
		argc--;
	}

	if (argc != 1)
	{
		(void)fprintf(stderr, "usage: %s [-<escape> ^<escape>] <device>\n", MyName);
		exit(1);
	}

	/*
	 *	Open device.  Try DEV, /dev/DEV & /dev/ttyDEV in that order.
	 */
	OpenDev(*argv);

	(void)signal(SIGINT, SIG_IGN);
	(void)signal(SIGQUIT, SIG_IGN);

	if (!UUCPlock())
		Error(0, "Device %s in use", TerminalName);

	IoctlDev();
	IoctlLocal();

	WriteAll(STDOUT_FILENO, "Connected.\r\n", 12);

	StartChild();

	Transmit();
}
