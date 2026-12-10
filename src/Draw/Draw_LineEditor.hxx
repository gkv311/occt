// This file is in the Public Domain and thus can freely be used for any purpose.
// The author disclaims any rights and liabilities.

#ifndef _Draw_LineEditor_HeaderFile
#define _Draw_LineEditor_HeaderFile

#include <Aspect_Handle.hxx>
#include <NCollection_Sequence.hxx>
#include <TCollection_AsciiString.hxx>

#include <memory>
#include <string>

#include <tcl.h> // for Tcl_Channel used by the POSIX interface

struct termios;

//! Line editor for the interactive DRAWEXE session (Linux, macOS, Windows).
//!
//! This class switches the terminal into the editing mode (canonical mode and echo disabled)
//! and processes the keystrokes:
//! - Left/Right arrows and Ctrl-B/F move the cursor within the line;
//! - Ctrl+Left/Right and Alt+Left/Right move the cursor between words;
//! - Up/Down arrows and Ctrl-P/N recall the input history of the session;
//! - Home/End, Delete, Backspace and Ctrl-A/E/K/U/W/Y provide common line editing;
//! - Ctrl-L clears the screen; Ctrl-D on the empty line terminates the session.
//!
//! On Windows the editor requires Windows 10+ console (supporting the virtual terminal output sequences).
//!
//! The input history is saved in a text file and restored on the next session.
//! The file location can be overridden with the CSF_DrawHistoryPath environment variable;
//! by default it is "$HOME/.draw_history" on POSIX and "%USERPROFILE%\.draw_history" on Windows.
//! The file is compacted (up to 1000 last lines) at session start and extended with each submitted command.
//!
//! The editor is completely event-driven on POSIX: StdinProc() pulls the pending keystrokes via Read()
//! each time the Tcl channel becomes readable, so that the Tcl event loop
//! (and the 3D viewers) keep working while the user is typing.
//! On Windows the keystrokes are consumed by the dedicated reader thread in the blocking manner.
//!
//! Ctrl-C is not intercepted by the editor - OSD::SetSignal() handler is expected to be used instead.
//!
//! Limitations:
//! - history file is not shared between concurrently running sessions;
//! - there is no Tab-completion (Tab is ignored);
//! - editing a line longer than the terminal width at the very bottom of the
//!   screen may scroll it out of the refresh anchoring until the next line.
class Draw_LineEditor
{
public:

  //! Result of processing the terminal input.
  enum LineStatus
  {
    LineStatus_None, //!< more input is needed, no complete line yet
    LineStatus_Line, //!< complete line has been submitted (returned in theLine)
    LineStatus_Eof   //!< end of input (Ctrl-D on empty line or closed input)
  };

  //! Maximum number of remembered input lines.
  static constexpr int THE_HISTORY_SIZE = 1000;

  //! Return global instance.
  static Draw_LineEditor& Instance();

public:

  //! Return TRUE if the editing mode is active (terminal is a TTY).
  bool IsActive() const { return myIsActive; }

  //! Switch the terminal into the editing mode and initialize the editor state.
  //! Ignored if environment variable is set to CSF_DrawHistory=0 and @p theToForce is FALSE.
  void Enable(Tcl_Channel theChannel, bool theToForce = false);

  //! Restore the terminal into the original mode. Also registered via atexit()
  //! (and via signal handlers on POSIX / console control handler on Windows)
  //! at Enable() to keep the terminal usable in all termination scenarios.
  void Disable();

  //! Re-arm terminal restore for the POSIX signals (e.g. after after OSD::SetSignal()),
  //! so that the terminal is restored before their default action teminates the process.
  //! Does nothing on Windows.
  void InstallSignalRestore();

  //! Consume the currently pending portion of the terminal input.
  //! @param theLine submitted line in UTF-8 encoding without the trailing newline,
  //!                valid only when LineStatus_Line is returned
  //! @param theChannel input channel switched to non-blocking mode
  //! @param theIsPartial TRUE when assembling a multi-line command (continuation)
  //! @return LineStatus_Line when the line has been submitted, LineStatus_Eof on end
  //!         of input, LineStatus_None when more input is needed
  LineStatus Read(TCollection_AsciiString& theLine,
                  Tcl_Channel theChannel,
                  bool theIsPartial);

  //! Set the prompt string to be displayed by the editor.
  //! To be called by the prompt printing code before the prompt is output.
  //! @param thePrompt prompt string, NULL resets to the default prompts
  void SetPrompt(const char* thePrompt)
  {
    myPromptText = thePrompt != nullptr ? thePrompt : std::string();
  }

private:

  //! Write the data to the standard output bypassing the Tcl channel buffering.
  void termWrite(const std::string& theData);

  //! Query the terminal width, fall back to 80 columns.
  void queryColumns();

  //! Switch the standard input descriptor between the blocking and non-blocking
  //! modes. The descriptor flag is shared with stdout/stderr of a terminal
  //! (the same open file description), hence it is set to non-blocking only
  //! while the pending input is polled, so that the raw output to the same
  //! descriptor (command results via std::cout) blocks instead of failing.
  void setStdinBlocking(bool theIsBlocking);

  //! Fetch the prompt string to display, falling back to the default prompts.
  std::string readPrompt()
  {
    if (!myPromptText.empty())
      return myPromptText;

    return myIsPartial ? "> " : "% ";
  }

  //! Redraw the prompt and the current line, positioning the cursor.
  //! The previous content is erased relative to the row anchored by myCursorRow.
  void refresh();

  //! Erase the text between the given byte offsets, saving it in the kill buffer.
  void killText(int theFrom, int theTo)
  {
    if (theFrom >= theTo)
      return;

    const int aNbKilled = theTo - theFrom;
    myKillRing = myBuffer.substr(theFrom, aNbKilled);
    myBuffer.erase (theFrom, aNbKilled);
    if (myCursor > theFrom)
      myCursor = myCursor - aNbKilled > theFrom ? myCursor - aNbKilled : theFrom;

    refresh();
  }

  //! Move the cursor one character left.
  void moveCursorLeft()
  {
    if (myCursor <= 0)
      return;

    --myCursor;
    while (myCursor > 0 && (myBuffer[myCursor] & 0xC0) == 0x80)
      --myCursor;

    refresh();
  }

  //! Move the cursor one character right.
  void moveCursorRight()
  {
    if (myCursor >= (int )myBuffer.size())
      return;

    ++myCursor;
    while (myCursor < (int )myBuffer.size() && (myBuffer[myCursor] & 0xC0) == 0x80)
      ++myCursor;

    refresh();
  }

  //! Move the cursor to the beginning of the previous word.
  void moveCursorPreviousWord();

  //! Move the cursor to the beginning of the next word.
  void moveCursorNextWord();

  //! Delete the character at the cursor position.
  void deleteCharAtCursor()
  {
    if (myCursor >= (int )myBuffer.size())
      return;

    int aTo = myCursor + 1;
    while (aTo < (int )myBuffer.size() && (myBuffer[aTo] & 0xC0) == 0x80)
      ++aTo;

    killText(myCursor, aTo);
  }

  //! Delete the character before the cursor position.
  void deleteCharBeforeCursor()
  {
    if (myCursor <= 0)
      return;

    int aFrom = myCursor - 1;
    while (aFrom > 0 && (myBuffer[aFrom] & 0xC0) == 0x80)
      --aFrom;

    killText(aFrom, myCursor);
  }

  //! Recall the previous (older) history entry; saves the current line as a draft.
  void historyPrevious();

  //! Recall the next (newer) history entry or restore the draft line.
  void historyNext();

  //! Kill the text from the cursor to the beginning of the previous word.
  void killPreviousWord();

  //! Clear the screen and redraw the line.
  void clearScreen()
  {
    if (myIsBlind)
      return;

    myCursorRow = 0;
    termWrite(std::string("\x1b[2J\x1b[H"));
    refresh();
  }

  //! Load the command history from the file, compacting the file in place.
  void historyLoad();

  //! Append the submitted command to the history file.
  void historyAppendLine(const std::string& theLine);

  //! Submit the current line, remember it in the history and reset the editor state.
  LineStatus submitLine(std::string& theLine);

  //! Dispatch the complete escape sequence.
  void escapeDispatch(char theFinal);

  //! Process a single keystroke byte.
  LineStatus feedByte(char theByte, std::string& theLine);

private:

  //! Compose the path of the command history file; empty means no persistence.
  static std::string historyFilePath();

private:

  int myNbColumns = 80;

  //! Activation state.
  bool myIsActive = false;

  //! Path of the command history file; empty when the persistence is unavailable.
  std::string myHistoryPath;

  //! Browsing history.
  NCollection_Sequence<std::string> myHistory;

  //! History browsing position; equal to myHistory.Size() when not browsing.
  int myHistPos = 0;

  //! Standard output is not a terminal - suppress the escape sequences output.
  bool myIsBlind = false;

  //! TRUE while assembling a multi-line command (continuation prompt).
  bool myIsPartial = false;

  //! Prompt string to display, set before the prompt is printed.
  std::string myPromptText;

  //! Current line content in UTF-8 encoding.
  std::string myBuffer;

  //! Cursor position within myBuffer as a byte offset.
  int myCursor = 0;

  //! Cursor row of the previous refresh relative to the prompt row (0-based),
  //! used as the anchor for clearing the previous content of the line.
  int myCursorRow = 0;

  //! Line content saved when leaving the current input to browse the history.
  std::string myDraft;
  bool myHasDraft = false;

  //! Single-slot kill buffer (Ctrl-K/U/W) recalled by Ctrl-Y.
  std::string myKillRing;

  //! State of the escape sequence parsing.
  enum EscMode
  {
    Esc_None, //!< normal character
    Esc_Esc,  //!< standalone ESC key pressed
    Esc_Csi,  //!< within "\x1b[...final" sequence
    Esc_Ss3   //!< within "\x1bO<final>" sequence
  };
  EscMode myEscMode = Esc_None;

  //! Accumulated parameters of the CSI sequence, e.g. "3" in "\x1b[3~".
  std::string myEscParams;

#if defined(_WIN32)
  Aspect_Handle myInputHandle  = nullptr;
  Aspect_Handle myOutputHandle = nullptr;
  unsigned long mySavedInMode  = 0;
  unsigned long mySavedOutMode = 0;
  bool          myOutIsConsole = false;
#else
  //! Terminal attributes saved before switching into the editing mode (POSIX).
  std::shared_ptr<termios> mySavedTermios;
#endif

};

#endif // _Draw_LineEditor_HeaderFile
