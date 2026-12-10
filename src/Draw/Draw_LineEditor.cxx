// This file is in the Public Domain and thus can freely be used for any purpose.
// The author disclaims any rights and liabilities.

#if defined(_WIN32)
  #include <windows.h>
#endif

#include <Draw_LineEditor.hxx>

#include <Draw_Window.hxx>
#include <OSD.hxx>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

#ifdef _WIN32
  // new API since Windows 10
  #ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
    #define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
  #endif
  #ifndef ENABLE_VIRTUAL_TERMINAL_INPUT
    #define ENABLE_VIRTUAL_TERMINAL_INPUT 0x0200
  #endif
#else
  #include <cerrno>
  #include <csignal>
  #include <sys/ioctl.h>
  #include <termios.h>
  #include <unistd.h>

  #if (TCL_MAJOR_VERSION < 9) && !defined(Tcl_Size)
  typedef int Tcl_Size; // ptrdiff_t since Tcl9, int before
  #endif
#endif

// =======================================================================
// function : Instance
// =======================================================================
Draw_LineEditor& Draw_LineEditor::Instance()
{
  static Draw_LineEditor anInstance;
  return anInstance;
}

// =======================================================================
// function : termWrite
// =======================================================================
void Draw_LineEditor::termWrite(const std::string& theData)
{
#if defined(_WIN32)
  if (myOutputHandle == nullptr || myOutputHandle == INVALID_HANDLE_VALUE)
    return;

  DWORD anOffset = 0;
  while (anOffset < theData.size())
  {
    DWORD aNbWritten = 0;
    if (!::WriteFile(myOutputHandle, theData.c_str() + anOffset,
                     (DWORD)(theData.size() - anOffset),
                     &aNbWritten, nullptr)
     || aNbWritten == 0)
      return;

    anOffset += aNbWritten;
  }
#else
  int aWritten = 0;
  while (aWritten < (int )theData.size())
  {
    ssize_t aRes = ::write(STDOUT_FILENO, theData.c_str() + aWritten, theData.size() - aWritten);
    if (aRes <= 0)
    {
      if (aRes < 0 && errno == EINTR)
        continue;

      return;
    }
    aWritten += aRes;
  }
#endif
}

// =======================================================================
// function : queryColumns
// =======================================================================
void Draw_LineEditor::queryColumns()
{
#if defined(_WIN32)
  CONSOLE_SCREEN_BUFFER_INFO aScreenInfo;
  if (::GetConsoleScreenBufferInfo(myOutputHandle, &aScreenInfo) && aScreenInfo.dwSize.X > 0)
    myNbColumns = aScreenInfo.dwSize.X;
  else
    myNbColumns = 80;
#else
  winsize aWinSize;
  if (::ioctl(STDOUT_FILENO, TIOCGWINSZ, &aWinSize) == 0 && aWinSize.ws_col > 0)
    myNbColumns = aWinSize.ws_col;
  else
    myNbColumns = 80;
#endif
}

// =======================================================================
// function : refresh
// =======================================================================
void Draw_LineEditor::refresh()
{
  if (myIsBlind)
    return;

  queryColumns();

  // Count the characters (Unicode code points) in the string;
  // when @p theBytes is non-negative, count only the first @p theBytes bytes.
  const auto charCount = [](const std::string& theStr, int theBytes = -1) -> int
  {
    int aNb = 0;
    const int aLen = theBytes >= 0 && theBytes <= (int )theStr.size() ? theBytes : (int )theStr.size();
    for (int anIndex = 0; anIndex < aLen; ++anIndex)
    {
      if ((theStr[anIndex] & 0xC0) != 0x80)
        ++aNb;
    }
    return aNb;
  };


  const std::string aPrompt = readPrompt();
  const int aPromptChars = charCount(aPrompt);
  const int aBufChars = charCount(myBuffer);
  const int aPosChars = aPromptChars + charCount(myBuffer, myCursor);
  const int aRows = (aPromptChars + aBufChars + myNbColumns - 1) / myNbColumns;
  // the terminal reports the cursor at the last column of the previous row
  // (with the wrap pending) when the position is a multiple of the width
  const int aCurRow = aPosChars == 0
                    ? 0 : (aPosChars % myNbColumns == 0
                         ? aPosChars / myNbColumns - 1
                         : aPosChars / myNbColumns);
  const int aCurCol = aPosChars % myNbColumns == 0 && aPosChars > 0
                    ? myNbColumns - 1 : aPosChars % myNbColumns;

  std::string aSeq = "\r";
  if (myCursorRow > 0)
    aSeq += "\x1b[" + std::to_string(myCursorRow) + "A";

  aSeq += "\x1b[0J";
  aSeq += aPrompt;
  aSeq += myBuffer;
  // after writing, the cursor is at the end of the last content row - normalize
  aSeq += "\r";
  if (aRows - 1 - aCurRow > 0)
    aSeq += "\x1b[" + std::to_string(aRows - 1 - aCurRow) + "A";

  if (aCurCol > 0)
    aSeq += "\x1b[" + std::to_string(aCurCol) + "C";

  termWrite(aSeq);
  myCursorRow = aCurRow;
}

// =======================================================================
// function : historyPrevious
// =======================================================================
void Draw_LineEditor::historyPrevious()
{
  if (myHistory.empty())
    return;

  if (myHistPos == (int )myHistory.size())
  {
    myDraft = myBuffer;
    myHasDraft = true;
  }
  myHistPos = myHistPos > 0 ? myHistPos - 1 : 0;
  myBuffer = myHistory[myHistPos];
  myCursor = (int )myBuffer.size();
  refresh();
}

// =======================================================================
// function : historyNext
// =======================================================================
void Draw_LineEditor::historyNext()
{
  if (myHistPos >= (int )myHistory.size())
    return;

  ++myHistPos;
  if (myHistPos == (int )myHistory.size())
  {
    myBuffer = myHasDraft ? myDraft : std::string();
    myHasDraft = false;
  }
  else
  {
    myBuffer = myHistory[myHistPos];
  }
  myCursor = (int )myBuffer.size();
  refresh();
}

// =======================================================================
// function : killPreviousWord
// =======================================================================
void Draw_LineEditor::killPreviousWord()
{
  int aFrom = myCursor;
  while (aFrom > 0 && (myBuffer[aFrom - 1] == ' ' || myBuffer[aFrom - 1] == '\t'))
    --aFrom;

  while (aFrom > 0)
  {
    if ((myBuffer[aFrom - 1] & 0xC0) == 0x80)
      --aFrom; // continuation byte of the same character
    else if (myBuffer[aFrom - 1] == ' ' || myBuffer[aFrom - 1] == '\t')
      break;
    else
      --aFrom;
  }
  killText(aFrom, myCursor);
}

// =======================================================================
// function : historyFilePath
// =======================================================================
std::string Draw_LineEditor::historyFilePath()
{
  const char* anEnvPath = getenv("DRAW_HISTORY");
  if (anEnvPath != nullptr && anEnvPath[0] != '\0')
    return anEnvPath;

#if defined(_WIN32)
  const char* aHomeDir = getenv("USERPROFILE");
#else
  const char* aHomeDir = getenv("HOME");
#endif
  if (aHomeDir == nullptr || aHomeDir[0] == '\0')
    return std::string();

  return std::string(aHomeDir) + "/.draw_history";
}

// =======================================================================
// function : historyLoad
// =======================================================================
void Draw_LineEditor::historyLoad()
{
  if (myHistoryPath.empty())
    return;

  std::ifstream aFile(myHistoryPath.c_str(), std::ios::in | std::ios::binary);
  if (!aFile.is_open())
    return;

  std::vector<std::string> aLines;
  std::string aLine;
  while (std::getline(aFile, aLine))
  {
    if (!aLine.empty() && aLine[aLine.size() - 1] == '\r')
      aLine.erase(aLine.size() - 1); // handle the Windows line endings

    if (aLine.empty()
     || (!aLines.empty() && aLines.back() == aLine))
      continue; // skip the empty and consecutive duplicate lines

    aLines.push_back(aLine);
    if ((int )aLines.size() > THE_HISTORY_SIZE)
      aLines.erase(aLines.begin());
  }
  aFile.close();
  if (aLines.empty())
    return;

  std::ofstream anOutFile(myHistoryPath.c_str(), std::ios::out | std::ios::trunc | std::ios::binary);
  if (anOutFile.is_open())
  {
    for (size_t anIter = 0; anIter < aLines.size(); ++anIter)
      anOutFile << aLines[anIter] << "\n";
  }
  myHistory = aLines;
}

// =======================================================================
// function : historyAppendLine
// =======================================================================
void Draw_LineEditor::historyAppendLine(const std::string& theLine)
{
  if (myHistoryPath.empty())
    return;

  std::ofstream aFile(myHistoryPath.c_str(), std::ios::out | std::ios::app | std::ios::binary);
  if (aFile.is_open())
    aFile << theLine << "\n";
}

// =======================================================================
// function : submitLine
// =======================================================================
Draw_LineEditor::LineStatus Draw_LineEditor::submitLine(std::string& theLine)
{
  theLine = myBuffer;
  if (!myBuffer.empty()
   && (myHistory.empty() || myHistory.back() != myBuffer))
  {
    myHistory.push_back(myBuffer);
    if ((int )myHistory.size() > THE_HISTORY_SIZE)
      myHistory.erase(myHistory.begin());

    historyAppendLine(myBuffer);
  }
#if defined(_WIN32)
  termWrite(std::string("\r\n"));
#else
  termWrite(std::string("\n")); // output processing translates it to \r\n
#endif
  myBuffer.clear();
  myCursor = 0;
  myCursorRow = 0;
  myHistPos = (int )myHistory.size();
  myHasDraft = false;
  myEscMode = Esc_None;
  return Draw_LineEditor::LineStatus_Line;
}

// =======================================================================
// function : escapeDispatch
// =======================================================================
void Draw_LineEditor::escapeDispatch(char theFinal)
{
  if (myEscMode == Esc_Ss3)
  {
    switch (theFinal)
    {
      case 'A': historyPrevious(); return;
      case 'B': historyNext();     return;
      case 'C': moveCursorRight(); return;
      case 'D': moveCursorLeft();  return;
      case 'H': myCursor = 0; refresh(); return;
      case 'F': myCursor = (int )myBuffer.size(); refresh(); return;
    }
    return;
  }
  // CSI sequence
  switch (theFinal)
  {
    case 'A': historyPrevious(); return;
    case 'B': historyNext();     return;
    case 'C': moveCursorRight(); return;
    case 'D': moveCursorLeft();  return;
    case 'H': myCursor = 0; refresh(); return;
    case 'F': myCursor = (int )myBuffer.size(); refresh(); return;
    case '~':
    {
      if (myEscParams == "1" || myEscParams == "7")
      {
        myCursor = 0;
        refresh();
      }
      else if (myEscParams == "3")
      {
        deleteCharAtCursor();
      }
      else if (myEscParams == "4" || myEscParams == "8")
      {
        myCursor = (int )myBuffer.size();
        refresh();
      }
      return;
    }
    default:
      return; // ignore unknown sequences (insert, page up/down, function keys, position report)
  }
}

// =======================================================================
// function : feedByte
// =======================================================================
Draw_LineEditor::LineStatus Draw_LineEditor::feedByte(char theByte, std::string& theLine)
{
  if (myEscMode != Esc_None)
  {
    switch (myEscMode)
    {
      case Esc_Esc:
      {
        if (theByte == '[')
        {
          myEscMode = Esc_Csi;
          myEscParams.clear();
        }
        else if (theByte == 'O')
        {
          myEscMode = Esc_Ss3;
        }
        else if (theByte != 0x1B)
        {
          myEscMode = Esc_None; // drop Meta+key combinations
        }
        return Draw_LineEditor::LineStatus_None;
      }
      case Esc_Csi:
      {
        if (theByte >= 0x40 && theByte <= 0x7E)
        {
          myEscMode = Esc_None;
          escapeDispatch(theByte);
        }
        else if (theByte >= 0x30 && theByte <= 0x3F)
        {
          myEscParams += theByte;
        }
        return Draw_LineEditor::LineStatus_None;
      }
      case Esc_Ss3:
      {
        myEscMode = Esc_None;
        escapeDispatch(theByte);
        return Draw_LineEditor::LineStatus_None;
      }
      case Esc_None:
        break;
    }
  }

  switch (theByte)
  {
    case 0x1B:    // Esc - beginning of the escape sequence (arrows, Home/End/Delete)
      myEscMode = Esc_Esc;
      return Draw_LineEditor::LineStatus_None;
    case 0x0D:    // Enter
    case 0x0A:
      return submitLine(theLine);
    case 0x7F:    // Backspace
    case 0x08:    // Ctrl-H
      deleteCharBeforeCursor();
      return Draw_LineEditor::LineStatus_None;
    case 0x01:    // Ctrl-A - beginning of the line
      myCursor = 0;
      refresh();
      return Draw_LineEditor::LineStatus_None;
    case 0x02:    // Ctrl-B - character left
      moveCursorLeft();
      return Draw_LineEditor::LineStatus_None;
    case 0x04:    // Ctrl-D - delete character / end of input on the empty line
      if (myBuffer.empty())
      {
#if defined(_WIN32)
        termWrite(std::string("\r\n"));
#else
        termWrite(std::string("\n"));
#endif
        return Draw_LineEditor::LineStatus_Eof;
      }
      deleteCharAtCursor();
      return Draw_LineEditor::LineStatus_None;
    case 0x05:    // Ctrl-E - end of the line
      myCursor = (int )myBuffer.size();
      refresh();
      return Draw_LineEditor::LineStatus_None;
    case 0x06:    // Ctrl-F - character right
      moveCursorRight();
      return Draw_LineEditor::LineStatus_None;
    case 0x09:    // Tab - no completion, ignored
    case 0x11:    // Ctrl-Q
    case 0x12:    // Ctrl-R
    case 0x13:    // Ctrl-S
    case 0x14:    // Ctrl-T
    case 0x16:    // Ctrl-V
    case 0x18:    // Ctrl-X
      return Draw_LineEditor::LineStatus_None;
    case 0x0B:    // Ctrl-K - kill to the end of the line
      killText(myCursor, (int )myBuffer.size());
      return Draw_LineEditor::LineStatus_None;
    case 0x0C:    // Ctrl-L - clear screen
      clearScreen();
      return Draw_LineEditor::LineStatus_None;
    case 0x0E:    // Ctrl-N - next history entry
      historyNext();
      return Draw_LineEditor::LineStatus_None;
    case 0x10:    // Ctrl-P - previous history entry
      historyPrevious();
      return Draw_LineEditor::LineStatus_None;
    case 0x15:    // Ctrl-U - kill to the beginning of the line
      killText(0, myCursor);
      return Draw_LineEditor::LineStatus_None;
    case 0x17:    // Ctrl-W - kill the previous word
      killPreviousWord();
      return Draw_LineEditor::LineStatus_None;
    case 0x19:    // Ctrl-Y - yank the killed text
      myBuffer.insert(myCursor, myKillRing);
      myCursor += (int )myKillRing.size();
      refresh();
      return Draw_LineEditor::LineStatus_None;
    default:
    {
      if ((unsigned char )theByte >= 0x20)
      {
        myBuffer.insert(myCursor, 1, theByte);
        ++myCursor;
        refresh();
      }
      return Draw_LineEditor::LineStatus_None;
    }
  }
}

#if defined(_WIN32)

//! Restore the console modes and keep the default handling of the control event
//! (the process is terminated; the CRT exit handlers might be skipped).
static BOOL WINAPI restoreOnCtrlEvent(DWORD theCtrlType)
{
  if ((theCtrlType == CTRL_C_EVENT || theCtrlType == CTRL_BREAK_EVENT)
    && OSD::SignalMode() != OSD_SignalMode_AsIs
    && OSD::SignalMode() != OSD_SignalMode_Unset)
  {
    return FALSE; // nothing to do
  }

  Draw_LineEditor::Instance().Disable();
  return FALSE;
}

//! Restore the console modes on the regular process exit.
static void disableOnTerminate()
{
  Draw_LineEditor::Instance().Disable();
}

#endif

// =======================================================================
// function : InstallSignalRestore
// =======================================================================
void Draw_LineEditor::InstallSignalRestore()
{
#ifdef _WIN32
  //
#else
  static constexpr int THE_SIGNALS[] = { SIGINT, SIGTERM, SIGQUIT };

  // restore the terminal attributes and re-raise the signal to keep its default effect
  struct sigaction anAction = {};
  anAction.sa_handler = [](int theSignal) -> void
  {
    Draw_LineEditor::Instance().Disable();
    signal(theSignal, SIG_DFL);
    raise(theSignal);
  };
  sigemptyset(&anAction.sa_mask);
  for (size_t aSigIter = 0; aSigIter < sizeof(THE_SIGNALS) / sizeof(THE_SIGNALS[0]); ++aSigIter)
  {
    // do not override OSD::SetSignal() hadler
    struct sigaction anOld = {};
    if (sigaction(THE_SIGNALS[aSigIter], nullptr, &anOld) == 0
     && anOld.sa_handler == SIG_DFL)
    {
      sigaction(THE_SIGNALS[aSigIter], &anAction, nullptr);
    }
  }
#endif
}

// =======================================================================
// function : Enable
// =======================================================================
void Draw_LineEditor::Enable(Tcl_Channel theChannel)
{
  if (myIsActive)
    return;

#ifdef _WIN32
  (void)theChannel;

  HANDLE anIn  = ::GetStdHandle(STD_INPUT_HANDLE);
  HANDLE anOut = ::GetStdHandle(STD_OUTPUT_HANDLE);
  if (anIn == nullptr || anIn == INVALID_HANDLE_VALUE)
    return;

  DWORD anInMode = 0;
  if (!::GetConsoleMode(anIn, &anInMode))
    return; // standard input is not a console

  myOutIsConsole = anOut != nullptr
                && anOut != INVALID_HANDLE_VALUE
                && ::GetConsoleMode(anOut, &mySavedOutMode) != 0;
  if (myOutIsConsole)
  {
    // enable the virtual terminal sequences processing on the output (Windows 10+)
    if (!::SetConsoleMode(anOut, mySavedOutMode | ENABLE_VIRTUAL_TERMINAL_PROCESSING))
    {
      myOutIsConsole = false;
      return;
    }
  }
  // disable the line input and echo, but keep the control key processing
  // (Ctrl-C still generates the console control event terminating the process,
  // with the console restored by restoreOnCtrlEvent() first)
  const DWORD aRawMode = (anInMode | ENABLE_VIRTUAL_TERMINAL_INPUT)
                       & ~(DWORD )(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_WINDOW_INPUT);
  if (!::SetConsoleMode(anIn, aRawMode))
  {
    if (myOutIsConsole)
    {
      ::SetConsoleMode(anOut, mySavedOutMode);
      myOutIsConsole = false;
    }
    return;
  }
  myInputHandle = anIn;
  myOutputHandle = anOut;
  mySavedInMode = anInMode;
  myIsBlind = !myOutIsConsole; // standard output is redirected - suppress the escape sequences
  myIsActive = true;
  myHistoryPath = historyFilePath();
  historyLoad();
  std::atexit(disableOnTerminate);
  // TerminateProcess() invoked on exit by Draw_Window skips the CRT exit handlers
  Draw_Window::AddCallbackBeforeTerminate(disableOnTerminate);
  ::SetConsoleCtrlHandler(restoreOnCtrlEvent, TRUE);
#else
  if (!isatty(STDIN_FILENO))
    return;

  mySavedTermios = std::make_shared<termios>();
  memset(mySavedTermios.get(), 0, sizeof(*mySavedTermios));
  if (tcgetattr(STDIN_FILENO, mySavedTermios.get()) != 0)
    return;

  termios aTermios = *mySavedTermios;
  // disable the canonical mode and echo, but keep the signal generation
  // (Ctrl-C/SIGINT still terminates the process, the terminal is restored first)
  // and the output processing (\n -> \r\n translation)
  aTermios.c_lflag &= ~(ICANON | ECHO | ECHONL | IEXTEN);
  aTermios.c_iflag &= ~(IXON | INLCR | IGNCR);
  aTermios.c_cc[VMIN] = 1;
  aTermios.c_cc[VTIME] = 0;
  if (tcsetattr(STDIN_FILENO, TCSADRAIN, &aTermios) != 0)
    return;

  // StdinProc() pulls the pending bytes in the non-blocking manner
  Tcl_SetChannelOption(NULL, theChannel, "-blocking", "0");

  myIsBlind = !isatty(STDOUT_FILENO);
  myIsActive = true;
  myHistoryPath = historyFilePath();
  historyLoad();
  std::atexit([]()->void
  {
    Instance().Disable();
  });
  InstallSignalRestore();
#endif
}

// =======================================================================
// function : Disable
// =======================================================================
void Draw_LineEditor::Disable()
{
  if (!myIsActive)
    return;

#ifdef _WIN32
  ::SetConsoleMode(myInputHandle, mySavedInMode);
  if (myOutIsConsole)
  {
    ::SetConsoleMode(myOutputHandle, mySavedOutMode);
    myOutIsConsole = false;
  }
#else
  if (mySavedTermios.get() != nullptr)
    tcsetattr(STDIN_FILENO, TCSADRAIN, mySavedTermios.get());
#endif

  myIsActive = false;
}

// =======================================================================
// function : Read
// =======================================================================
Draw_LineEditor::LineStatus Draw_LineEditor::Read(TCollection_AsciiString& theLine,
                                                  Tcl_Channel theChannel,
                                                  bool theIsPartialLine)
{
  if (!myIsActive)
    return LineStatus_None;

#ifdef _WIN32
  (void)theChannel, (void)theIsPartialLine;

  // Convert the line delivered by the console encoded with the console input
  // codepage (unlike POSIX terminals delivering UTF-8) into UTF-8 expected by
  // the caller; characters not representable in the codepage are lost, as the
  // console substitutes them by '?' even before the delivery.
  const auto toUtf8 = [](const std::string& theLine) -> std::string
  {
    const UINT aCodePage = ::GetConsoleCP();
    if (aCodePage == 0 || aCodePage == CP_UTF8)
      return theLine;

    const int aNbWide = ::MultiByteToWideChar(aCodePage, 0, theLine.c_str(), (int )theLine.size(), nullptr, 0);
    if (aNbWide <= 0)
      return theLine;

    std::wstring aWide((size_t )aNbWide, L'\0');
    if (::MultiByteToWideChar(aCodePage, 0, theLine.c_str(), (int )theLine.size(), &aWide[0], aNbWide) <= 0)
      return theLine;

    const int aNbUtf8 = ::WideCharToMultiByte(CP_UTF8, 0, aWide.c_str(), aNbWide, nullptr, 0, nullptr, nullptr);
    if (aNbUtf8 <= 0)
      return theLine;

    std::string anUtf8((size_t )aNbUtf8, '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, aWide.c_str(), aNbWide, &anUtf8[0], aNbUtf8, nullptr, nullptr);
    return anUtf8;
  };

  std::string aLine;
  for (;;)
  {
    char aByte = '\0';
    DWORD aNbRead = 0;
    if (!::ReadFile(myInputHandle, &aByte, 1, &aNbRead, nullptr) || aNbRead == 0)
      return LineStatus_Eof;

    const LineStatus aStatus = feedByte(aByte, aLine);
    if (aStatus != LineStatus_None)
    {
      if (aStatus == LineStatus_Line)
        theLine = toUtf8(aLine).c_str();

      return aStatus;
    }
  }
#else

  myIsPartial = theIsPartialLine;
  // ensure the Tcl output (e.g. the prompt) is written before our escape sequences
  Tcl_Channel anOutChannel = Tcl_GetStdChannel(TCL_STDOUT);
  if (anOutChannel != NULL)
    Tcl_Flush (anOutChannel);

  std::string aLine;
  for (;;)
  {
    char aByte = '\0';
    const Tcl_Size aNbRead = Tcl_ReadRaw(theChannel, &aByte, 1);
    if (aNbRead == 0)
      return LineStatus_Eof;

    if (aNbRead < 0)
    {
      // EAGAIN - no more pending input; a lone ESC key press is dropped
      if (myEscMode == Esc_Esc)
        myEscMode = Esc_None;

      return LineStatus_None;
    }
    const LineStatus aStatus = feedByte(aByte, aLine);
    if (aStatus != LineStatus_None)
    {
      if (aStatus == LineStatus_Line)
        theLine = aLine.c_str();

      return aStatus;
    }
  }
#endif
}
