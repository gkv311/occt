// This file is in the Public Domain and thus can freely be used for any purpose.
// The author disclaims any rights and liabilities.

#if defined(_WIN32)
  #include <windows.h>
#endif

#include <Draw_LineEditor.hxx>

#include <Draw_Window.hxx>
#include <NCollection_UtfIterator.hxx>
#include <NCollection_UtfString.hxx>
#include <OSD.hxx>
#include <OSD_Environment.hxx>
#include <Standard_ReadLineBuffer.hxx>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

#ifdef _WIN32
  // new API since Windows 10
  #ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
    #define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
  #endif
  #ifndef WCH_NONE
    #define WCH_NONE 0xF000
  #endif
  #ifndef WCH_DEAD
    #define WCH_DEAD 0xF001
  #endif
#else
  #include <cerrno>
  #include <csignal>
  #include <fcntl.h>
  #include <poll.h>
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

  // write wide characters as is (however, console output codepage
  // might be unable to represent some characters)
  const NCollection_UtfWideString aWide(theData.c_str());
  const DWORD aNbWide = DWORD(aWide.Size() / sizeof(wchar_t));
  DWORD anOffset = 0;
  while (anOffset < aNbWide)
  {
    DWORD aNbWritten = 0;
    if (!::WriteConsoleW(myOutputHandle, aWide.ToCString() + anOffset,
                         aNbWide - anOffset, &aNbWritten, nullptr)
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

      if (aRes < 0 && errno == EAGAIN)
      {
        // the terminal output buffer is temporarily full
        // (the descriptor is switched into the non-blocking mode while polling the input);
        // wait for the writability just like a blocking write() would do
        pollfd aPollFd = { STDOUT_FILENO, POLLOUT, 0 };
        if (::poll (&aPollFd, 1, -1) > 0 && (aPollFd.revents & POLLOUT) != 0)
          continue;
      }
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
// function : setStdinBlocking
// =======================================================================
void Draw_LineEditor::setStdinBlocking(bool theIsBlocking)
{
#if !defined(_WIN32)
  // Only the O_NONBLOCK flag is toggled - other flags of the open file
  // description (shared by the standard descriptors of a terminal) are kept.
  const int aFlags = ::fcntl(STDIN_FILENO, F_GETFL);
  if (aFlags < 0
   || ::fcntl(STDIN_FILENO, F_SETFL,
              theIsBlocking ? (aFlags & ~O_NONBLOCK) : (aFlags | O_NONBLOCK)) != 0)
  {
    return;
  }
#else
  (void )theIsBlocking;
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
  if (myHistory.IsEmpty())
    return;

  if (myHistPos == myHistory.Size())
  {
    myDraft = myBuffer;
    myHasDraft = true;
  }
  myHistPos = myHistPos > 0 ? myHistPos - 1 : 0;
  myBuffer = myHistory.Value(myHistPos + 1);
  myCursor = (int )myBuffer.size();
  refresh();
}

// =======================================================================
// function : historyNext
// =======================================================================
void Draw_LineEditor::historyNext()
{
  if (myHistPos >= myHistory.Size())
    return;

  ++myHistPos;
  if (myHistPos == myHistory.Size())
  {
    myBuffer = myHasDraft ? myDraft : std::string();
    myHasDraft = false;
  }
  else
  {
    myBuffer = myHistory.Value(myHistPos + 1);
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
// function : moveCursorPreviousWord
// =======================================================================
void Draw_LineEditor::moveCursorPreviousWord()
{
  int aPos = myCursor;
  // skip the whitespace to the left, then the word itself
  while (aPos > 0 && (myBuffer[aPos - 1] == ' ' || myBuffer[aPos - 1] == '\t'))
    --aPos;

  while (aPos > 0 && !(myBuffer[aPos - 1] == ' ' || myBuffer[aPos - 1] == '\t'))
    --aPos;

  if (aPos != myCursor)
  {
    myCursor = aPos;
    refresh();
  }
}

// =======================================================================
// function : moveCursorNextWord
// =======================================================================
void Draw_LineEditor::moveCursorNextWord()
{
  const int aSize = (int )myBuffer.size();
  int aPos = myCursor;
  // skip the whitespace to the right, then the word itself
  while (aPos < aSize && (myBuffer[aPos] == ' ' || myBuffer[aPos] == '\t'))
    ++aPos;

  while (aPos < aSize && !(myBuffer[aPos] == ' ' || myBuffer[aPos] == '\t'))
    ++aPos;

  if (aPos != myCursor)
  {
    myCursor = aPos;
    refresh();
  }
}

// =======================================================================
// function : historyFilePath
// =======================================================================
std::string Draw_LineEditor::historyFilePath()
{
  const TCollection_AsciiString anEnvPath = OSD_Environment("CSF_DrawHistoryPath").Value();
  if (!anEnvPath.IsEmpty())
    return anEnvPath.ToCString();

  const TCollection_AsciiString aHomeDir =
#if defined(_WIN32)
    OSD_Environment("USERPROFILE").Value();
#else
    OSD_Environment("HOME").Value();
#endif
  if (aHomeDir.IsEmpty())
    return std::string();

  return std::string(aHomeDir.ToCString()) + "/.draw_history";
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

  static constexpr size_t THE_HISTORY_BUFFER_SIZE = 4096;

  Standard_ReadLineBuffer aReader(THE_HISTORY_BUFFER_SIZE);
  NCollection_Sequence<std::string> aLines;

  bool wasFiltered = false;
  size_t aLineLen = 0;
  for (;;)
  {
    const char* aLineRaw = aReader.ReadLine(aFile, aLineLen);
    if (aLineRaw == nullptr)
      break;

    const std::string aLine(aLineRaw, aLineLen);
    if (aLine.empty()
     || (!aLines.IsEmpty() && aLines.Last() == aLine))
    {
      wasFiltered = true;
      continue; // skip the empty and consecutive duplicate lines
    }

    if (aLine == "exit")
    {
      wasFiltered = true;
      continue; // skip 'exit' entries
    }

    aLines.Append(aLine);
    if (aLines.Size() > THE_HISTORY_SIZE)
    {
      wasFiltered = true;
      aLines.Remove(aLines.Lower());
    }
  }
  if (aLines.IsEmpty())
    return;

  aFile.close();
  (void)wasFiltered;
  //if (wasFiltered)
  {
    std::ofstream anOutFile(myHistoryPath.c_str(), std::ios::out | std::ios::trunc | std::ios::binary);
    if (anOutFile.is_open())
    {
      for (const std::string& anIter : aLines)
        anOutFile << anIter << "\n";
    }
  }

  myHistory = aLines;
  myHistPos = myHistory.Size();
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
   && (myHistory.IsEmpty() || myHistory.Last() != myBuffer))
  {
    myHistory.Append(myBuffer);
    if (myHistory.Size() > THE_HISTORY_SIZE)
      myHistory.Remove(myHistory.Lower());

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
  myHistPos = myHistory.Size();
  myHasDraft = false;
  myEscMode = Esc_None;
  return Draw_LineEditor::LineStatus_Line;
}

//! Returns TRUE when the CSI sequence final key is modified by Ctrl/Alt/Shift
//! (xterm modifier parameter, e.g. "1;5" in "\x1b[1;5D" for Ctrl+Left).
//! A bare numeric parameter (e.g. "5" in "\x1b[5C" - repeat count) is not a modifier.
static bool isModifiedKey(const std::string& theParams)
{
  const size_t aSemicolon = theParams.find(';');
  if (aSemicolon == std::string::npos)
    return false;

  int aModifier = 0;
  for (size_t anIter = aSemicolon + 1; anIter < theParams.size()
    && theParams[anIter] >= '0' && theParams[anIter] <= '9'; ++anIter)
  {
    aModifier = aModifier * 10 + (theParams[anIter] - '0');
  }
  return aModifier >= 2; // 1 = unmodified; 2 = Shift, 3 = Alt, 5 = Ctrl (xterm encoding)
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
    case 'C':
      if (isModifiedKey(myEscParams))
        moveCursorNextWord();
      else
        moveCursorRight();
      return;
    case 'D':
      if (isModifiedKey(myEscParams))
        moveCursorPreviousWord();
      else
        moveCursorLeft();
      return;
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

//! Returns TRUE when UTF-8 character ending at the given offset
//! within the buffer has been completely accumulated.
static bool isUtf8CharComplete(const std::string& theBuffer, int theEnd)
{
  int aPos = theEnd - 1;
  while (aPos >= 0 && (theBuffer[aPos] & 0xC0) == 0x80)
    --aPos;

  if (aPos < 0)
    return true; // leading byte not found - treat as complete character

  const int aNbBytes = NCollection_Utf8Iter::Utf8BytesByLead((Standard_Utf8UChar )theBuffer[aPos]);
  return (theEnd - aPos) >= aNbBytes;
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
        else if (theByte == 'b')
        {
          myEscMode = Esc_None;
          moveCursorPreviousWord(); // Option+B on macOS
        }
        else if (theByte == 'f')
        {
          myEscMode = Esc_None;
          moveCursorNextWord(); // Option+F on macOS
        }
        else if (theByte != 0x1B)
        {
          myEscMode = Esc_None; // drop other Meta+key combinations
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
        if (isUtf8CharComplete(myBuffer, myCursor))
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
void Draw_LineEditor::Enable(Tcl_Channel theChannel, bool theToForce)
{
  if (myIsActive)
    return;

  if (!theToForce)
  {
    TCollection_AsciiString aDrawEnv = OSD_Environment("CSF_DrawHistory").Value();
    aDrawEnv.LowerCase();
    if (!aDrawEnv.IsEmpty() && aDrawEnv != "1" && aDrawEnv != "on")
      return;
  }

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
  // disable the line input, echo, and mouse events, but keep the control key processing
  // (Ctrl-C still generates the console control event terminating the process,
  // with the console restored by restoreOnCtrlEvent() first)
  const DWORD aRawMode = anInMode
                       & ~(DWORD )(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_WINDOW_INPUT | ENABLE_MOUSE_INPUT);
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
  // the non-blocking flag of the descriptor is cleared back immediately:
  // fd 0/1/2 of a terminal share the same open file description,
  // and a non-blocking stdout would make the raw output (command results printed via std::cout)
  // fail with EAGAIN when the terminal consumer lags behind;
  // the input polling switches the flag temporarily within Read()
  setStdinBlocking(true);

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

  std::string aLine;
  wchar_t aPendingSurrogate = L'\0';
  for (;;)
  {
    INPUT_RECORD anEvent = {};
    DWORD aNbEvents = 0;
    if (!::ReadConsoleInputW(myInputHandle, &anEvent, 1, &aNbEvents) || aNbEvents == 0)
      return LineStatus_Eof;

    if (anEvent.EventType != KEY_EVENT || !anEvent.Event.KeyEvent.bKeyDown)
      continue;

    const KEY_EVENT_RECORD& aKey = anEvent.Event.KeyEvent;
    // drop plain Alt combinations like the Meta+key on POSIX, except Alt+Left/Right
    // used for word jumping; AltGr (Right Alt + Left Ctrl) combinations are kept
    // as producing regular characters
    const bool isPlainAltKey = (aKey.dwControlKeyState & LEFT_ALT_PRESSED) != 0
                            && (aKey.dwControlKeyState & RIGHT_ALT_PRESSED) == 0
                            && aKey.wVirtualKeyCode != VK_LEFT
                            && aKey.wVirtualKeyCode != VK_RIGHT;
    if (isPlainAltKey)
      continue;

    const wchar_t aChar = aKey.uChar.UnicodeChar;
    if (aChar == L'\0')
    {
      // keys without character mapping
      const bool isWordJumpKey = (aKey.dwControlKeyState
        & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED | LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) != 0;
      switch (aKey.wVirtualKeyCode)
      {
        case VK_UP:     historyPrevious(); break;
        case VK_DOWN:   historyNext(); break;
        case VK_LEFT:
          if (isWordJumpKey)
            moveCursorPreviousWord();
          else
            moveCursorLeft();
          break;
        case VK_RIGHT:
          if (isWordJumpKey)
            moveCursorNextWord();
          else
            moveCursorRight();
          break;
        case VK_HOME:   myCursor = 0; refresh(); break;
        case VK_END:    myCursor = (int)myBuffer.size(); refresh(); break;
        case VK_DELETE: deleteCharAtCursor(); break;
      }
      continue;
    }

    if (aChar == WCH_NONE || aChar == WCH_DEAD || aChar == L'\x1B')
      continue; // dead keys and line ESC

    const wchar_t aHighSurrogate = aPendingSurrogate;
    aPendingSurrogate = L'\0';
    wchar_t aPair[3] = { aChar, L'\0', L'\0' };
    if (aHighSurrogate != L'\0')
    {
      if (aChar >= 0xDC00 && aChar <= 0xDFFF)
      {
        aPair[0] = aHighSurrogate;
        aPair[1] = aChar;
      }
      else
      {
        continue; // drop incomplete pair
      }
    }
    else if (aChar >= 0xD800 && aChar <= 0xDBFF)
    {
      aPendingSurrogate = aChar;
      continue;
    }

    // TODO iterator
    const NCollection_Utf8String aUtf8Char(aPair);
    for (int aByteIter = 0; aByteIter < aUtf8Char.Size(); ++aByteIter)
    {
      const LineStatus aStatus = feedByte(aUtf8Char.ToCString()[aByteIter], aLine);
      if (aStatus != LineStatus_None)
      {
        if (aStatus == LineStatus_Line)
          theLine = aLine.c_str();

        return aStatus;
      }
    }
  }
#else

  myIsPartial = theIsPartialLine;
  // ensure the Tcl output (e.g. the prompt) is written before our escape sequences
  Tcl_Channel anOutChannel = Tcl_GetStdChannel(TCL_STDOUT);
  if (anOutChannel != NULL)
    Tcl_Flush (anOutChannel);

  // poll the pending input in the non-blocking manner;
  // descriptor is restored to the blocking mode on every exit, so that the output performed between the input events
  // (command results via std::cout to the same open file description of the terminal) is not broken by EAGAIN
  setStdinBlocking(false);
  std::string aLine;
  for (;;)
  {
    char aByte = '\0';
    const Tcl_Size aNbRead = Tcl_ReadRaw(theChannel, &aByte, 1);
    if (aNbRead == 0)
    {
      setStdinBlocking(true);
      return LineStatus_Eof;
    }

    if (aNbRead < 0)
    {
      // EAGAIN - no more pending input; a lone ESC key press is dropped
      if (myEscMode == Esc_Esc)
        myEscMode = Esc_None;

      setStdinBlocking(true);
      return LineStatus_None;
    }
    const LineStatus aStatus = feedByte(aByte, aLine);
    if (aStatus != LineStatus_None)
    {
      if (aStatus == LineStatus_Line)
        theLine = aLine.c_str();

      setStdinBlocking(true);
      return aStatus;
    }
  }
#endif
}
