// Created by: Kirill Gavrilov
// Copyright (c) 2018 OPEN CASCADE SAS
//
// This file is part of Open CASCADE Technology software library.
//
// This library is free software; you can redistribute it and/or modify it under
// the terms of the GNU Lesser General Public License version 2.1 as published
// by the Free Software Foundation, with special exception defined in the file
// OCCT_LGPL_EXCEPTION.txt. Consult the file LICENSE_LGPL_21.txt included in OCCT
// distribution for complete text of the license and disclaimer of any warranty.
//
// Alternatively, this file may be used under the terms of Open CASCADE
// commercial license or contractual agreement.

#ifdef _WIN32
  #include <windows.h>
#else
  #include <pthread.h>
  #include <unistd.h>
  #include <errno.h>
  #include <sys/time.h>
#endif

#include "Standard_Condition.hxx"

namespace
{
#ifndef _WIN32
  //! clock_gettime() wrapper.
  static void conditionGetRealTime (struct timespec& theTime)
  {
  #if defined(__APPLE__)
    struct timeval aTime;
    gettimeofday (&aTime, NULL);
    theTime.tv_sec  = aTime.tv_sec;
    theTime.tv_nsec = aTime.tv_usec * 1000;
  #else
    clock_gettime (CLOCK_REALTIME, &theTime);
  #endif
  }

  //! Handle one second overflow timespec.tv_nsec to avoid getting error from pthread_cond_timedwait().
  //! Only exactly one second positive overflow is tested!
  static void normalizeTimespecNSec(struct timespec& theTime)
  {
    if (theTime.tv_nsec >= 1000000000)
    {
      theTime.tv_sec  += 1;
      theTime.tv_nsec -= 1000000000;
    }
  }
#endif
}

// =======================================================================
// function : Standard_Condition
// purpose  :
// =======================================================================
Standard_Condition::Standard_Condition (bool theIsSet)
#ifdef _WIN32
: myEvent((void* )::CreateEvent (0, true, theIsSet, NULL))
#else
: myFlag (theIsSet)
#endif
{
#ifndef _WIN32
  pthread_mutex_init(&myMutex, 0);
  pthread_cond_init (&myCond,  0);
#endif
}

// =======================================================================
// function : ~Standard_Condition
// purpose  :
// =======================================================================
Standard_Condition::~Standard_Condition()
{
#ifdef _WIN32
  ::CloseHandle ((HANDLE )myEvent);
#else
  pthread_mutex_destroy(&myMutex);
  pthread_cond_destroy (&myCond);
#endif
}

// =======================================================================
// function : Set
// purpose  :
// =======================================================================
void Standard_Condition::Set()
{
#ifdef _WIN32
  ::SetEvent ((HANDLE )myEvent);
#else
  pthread_mutex_lock(&myMutex);
  myFlag = true;
  pthread_cond_broadcast(&myCond);
  pthread_mutex_unlock  (&myMutex);
#endif
}

// =======================================================================
// function : Reset
// purpose  :
// =======================================================================
void Standard_Condition::Reset()
{
#ifdef _WIN32
  ::ResetEvent ((HANDLE )myEvent);
#else
  pthread_mutex_lock (&myMutex);
  myFlag = false;
  pthread_mutex_unlock (&myMutex);
#endif
}

// =======================================================================
// function : Wait
// purpose  :
// =======================================================================
void Standard_Condition::Wait()
{
#ifdef _WIN32
  ::WaitForSingleObject ((HANDLE )myEvent, INFINITE);
#else
  pthread_mutex_lock (&myMutex);
  // wait in a loop, as pthread_cond_wait() may return on a spurious wakeup or caught signal
  // (this is unnecessary for glibc implementation, but actually happen on systems like macOS on SIGCHLD signal)
  while (!myFlag)
  {
    pthread_cond_wait (&myCond, &myMutex);
  }
  pthread_mutex_unlock (&myMutex);
#endif
}

// =======================================================================
// function : Wait
// purpose  :
// =======================================================================
bool Standard_Condition::Wait (int theTimeMilliseconds)
{
#ifdef _WIN32
  return (::WaitForSingleObject ((HANDLE )myEvent, (DWORD )theTimeMilliseconds) != WAIT_TIMEOUT);
#else
  bool isSignalled = true;
  pthread_mutex_lock (&myMutex);
  if (!myFlag)
  {
    struct timespec aTimeout;
    conditionGetRealTime(aTimeout);
    aTimeout.tv_sec  += (theTimeMilliseconds / 1000);
    aTimeout.tv_nsec += long((theTimeMilliseconds % 1000) * 1000000);
    normalizeTimespecNSec(aTimeout);
    if (pthread_cond_timedwait (&myCond, &myMutex, &aTimeout) != ETIMEDOUT)
    {
      // pthread_cond_timedwait() may return on a spurious wakeup or caught signal;
      // myFlag should be returned instead of ETIMEDOUT status check
      // (no loop is here as this method returns the status and timeout is only a suggestion)
    }
    isSignalled = myFlag;
  }
  pthread_mutex_unlock (&myMutex);
  return isSignalled;
#endif
}

// =======================================================================
// function : Check
// purpose  :
// =======================================================================
bool Standard_Condition::Check()
{
#ifdef _WIN32
  return (::WaitForSingleObject ((HANDLE )myEvent, (DWORD )0) != WAIT_TIMEOUT);
#else
  bool isSignalled = true;
  pthread_mutex_lock (&myMutex);
  if (!myFlag)
  {
    struct timespec aTimeout;
    conditionGetRealTime(aTimeout);
    aTimeout.tv_nsec += 100;
    normalizeTimespecNSec(aTimeout);
    if (pthread_cond_timedwait (&myCond, &myMutex, &aTimeout) != ETIMEDOUT)
    {
      // pthread_cond_timedwait() may return on a spurious wakeup or caught signal, so always check myFlag
    }
    isSignalled = myFlag;
  }
  pthread_mutex_unlock (&myMutex);
  return isSignalled;
#endif
}

// =======================================================================
// function : CheckReset
// purpose  :
// =======================================================================
bool Standard_Condition::CheckReset()
{
#ifdef _WIN32
  const bool wasSignalled = (::WaitForSingleObject ((HANDLE )myEvent, (DWORD )0) != WAIT_TIMEOUT);
  ::ResetEvent ((HANDLE )myEvent);
  return wasSignalled;
#else
  pthread_mutex_lock (&myMutex);
  bool wasSignalled = myFlag;
  if (!myFlag)
  {
    struct timespec aTimeout;
    conditionGetRealTime(aTimeout);
    aTimeout.tv_nsec += 100;
    normalizeTimespecNSec(aTimeout);
    if (pthread_cond_timedwait (&myCond, &myMutex, &aTimeout) != ETIMEDOUT)
    {
      // pthread_cond_timedwait() may return on a spurious wakeup or caught signal, so always check myFlag
    }
    wasSignalled = myFlag;
  }
  myFlag = false;
  pthread_mutex_unlock (&myMutex);
  return wasSignalled;
#endif
}
