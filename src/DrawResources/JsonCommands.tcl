#!/usr/bin/env wish
#
# This file is in the Public Domain and thus can freely be used for any purpose.
# The author disclaims any rights and liabilities.
#
# The JSON viewer written in Tcl/Tk.

namespace eval JsonCommands {
  variable myWinIds 0
  variable myIsTkLoaded 0
  # per-treeview dict: item id -> tagged value {type payload}
  variable myItems [dict create]
  # keys with duplicated names
  variable myDuplicates {}
}

# Simple JSON parser, every value is returned as a tagged pair {type payload}
# so that containers can be told apart from strings during traversal:
# - object  -> payload is a dict (insertion-ordered)
# - array   -> payload is a list
# - string / number / literal -> payload is the plain text

proc JsonCommands::skipWhitespace {theStr theIdxVar} {
  upvar 1 $theIdxVar aIdx
  set aLen [string length $theStr]
  while {$aIdx < $aLen} {
    switch -- [string index $theStr $aIdx] {
      " " - "\t" - "\n" - "\r" { incr aIdx }
      default { break }
    }
  }
}

proc JsonCommands::formatError {theMsg theStr theIdx} {
  set aFrom [expr {$theIdx > 20 ? $theIdx - 20 : 0}]
  set aNear [string range $theStr $aFrom [expr {$theIdx + 20}]]
  return -code error [format {%s at offset %i (near "%s")} $theMsg $theIdx $aNear]
}

proc JsonCommands::parseJson {theStr theIdxVar} {
  upvar 1 $theIdxVar aIdx
  JsonCommands::skipWhitespace $theStr aIdx
  set aLen [string length $theStr]
  if {$aIdx >= $aLen} {
    return -code error [JsonCommands::formatError "unexpected end of input" $theStr $aIdx]
  }
  set aChar [string index $theStr $aIdx]
  if {$aChar eq "\{"} { return [JsonCommands::parseObject $theStr aIdx] }
  if {$aChar eq "\["} { return [JsonCommands::parseArray $theStr aIdx] }
  if {$aChar eq "\""} { return [list string [JsonCommands::parseString $theStr aIdx]] }
  if {$aChar eq "-" || [string is digit $aChar]} { return [list number [JsonCommands::parseNumber $theStr aIdx]] }
  return [list literal [JsonCommands::parseLiteral $theStr aIdx]]
}

proc JsonCommands::parseObject {theStr theIdxVar} {
  upvar 1 $theIdxVar aIdx
  incr aIdx
  set aDict [dict create]
  set aLen [string length $theStr]
  JsonCommands::skipWhitespace $theStr aIdx
  if {$aIdx < $aLen && [string index $theStr $aIdx] eq "\}"} {
    incr aIdx
    return [list object $aDict]
  }
  while {1} {
    JsonCommands::skipWhitespace $theStr aIdx
    if {$aIdx >= $aLen || [string index $theStr $aIdx] ne "\""} {
      return -code error [JsonCommands::formatError "expected object key" $theStr $aIdx]
    }
    set aKey [JsonCommands::parseString $theStr aIdx]
    JsonCommands::skipWhitespace $theStr aIdx
    if {$aIdx >= $aLen || [string index $theStr $aIdx] ne ":"} {
      return -code error [JsonCommands::formatError "expected ':' after object key" $theStr $aIdx]
    }
    incr aIdx
    set aValue [JsonCommands::parseJson $theStr aIdx]
    if {[dict exists $aDict $aKey]} {
      # duplicate key: keep every occurrence as a "multi" payload
      set aReps [JsonCommands::repsOf [dict get $aDict $aKey]]
      lappend aReps $aValue
      dict set aDict $aKey [list multi $aReps]
      variable myDuplicates
      lappend myDuplicates $aKey
    } else {
      dict set aDict $aKey $aValue
    }
    JsonCommands::skipWhitespace $theStr aIdx
    if {$aIdx >= $aLen} {
      return -code error [JsonCommands::formatError "unexpected end of object" $theStr $aIdx]
    }
    set aChar [string index $theStr $aIdx]
    if {$aChar eq ","} { incr aIdx ; continue }
    if {$aChar eq "\}"} { incr aIdx ; return [list object $aDict] }
    return -code error [JsonCommands::formatError "expected ',' or '\}' in object" $theStr $aIdx]
  }
}

proc JsonCommands::parseArray {theStr theIdxVar} {
  upvar 1 $theIdxVar aIdx
  incr aIdx
  set aList {}
  set aLen [string length $theStr]
  JsonCommands::skipWhitespace $theStr aIdx
  if {$aIdx < $aLen && [string index $theStr $aIdx] eq "\]"} {
    incr aIdx
    return [list array $aList]
  }
  while {1} {
    lappend aList [JsonCommands::parseJson $theStr aIdx]
    JsonCommands::skipWhitespace $theStr aIdx
    if {$aIdx >= $aLen} {
      return -code error [JsonCommands::formatError "unexpected end of array" $theStr $aIdx]
    }
    set aChar [string index $theStr $aIdx]
    if {$aChar eq ","} { incr aIdx ; continue }
    if {$aChar eq "\]"} { incr aIdx ; return [list array $aList] }
    return -code error [JsonCommands::formatError "expected ',' or ']' in array" $theStr $aIdx]
  }
}

proc JsonCommands::parseString {theStr theIdxVar} {
  upvar 1 $theIdxVar aIdx
  incr aIdx
  set aRes ""
  set aLen [string length $theStr]
  while {1} {
    if {$aIdx >= $aLen} {
      return -code error [JsonCommands::formatError "unterminated string" $theStr $aIdx]
    }
    set aChar [string index $theStr $aIdx]
    if {$aChar eq "\""} { incr aIdx ; return $aRes }
    if {$aChar ne "\\"} {
      append aRes $aChar
      incr aIdx
      continue
    }
    incr aIdx
    if {$aIdx >= $aLen} {
      return -code error [JsonCommands::formatError "unterminated escape sequence" $theStr $aIdx]
    }
    set anEsc [string index $theStr $aIdx]
    if       {$anEsc eq "\""} { append aRes "\""  ; incr aIdx
    } elseif {$anEsc eq "\\"} { append aRes "\\"  ; incr aIdx
    } elseif {$anEsc eq "/"}  { append aRes "/"   ; incr aIdx
    } elseif {$anEsc eq "b"}  { append aRes "\b"  ; incr aIdx
    } elseif {$anEsc eq "f"}  { append aRes "\f"  ; incr aIdx
    } elseif {$anEsc eq "n"}  { append aRes "\n"  ; incr aIdx
    } elseif {$anEsc eq "r"}  { append aRes "\r"  ; incr aIdx
    } elseif {$anEsc eq "t"}  { append aRes "\t"  ; incr aIdx
    } elseif {$anEsc eq "u"}  {
      set aHex [string range $theStr [expr {$aIdx + 1}] [expr {$aIdx + 4}]]
      if {[string length $aHex] < 4 || ![string is xdigit $aHex]} {
        return -code error [JsonCommands::formatError "invalid \\u escape" $theStr $aIdx]
      }
      incr aIdx 5
      set aCode [scan $aHex %x]
      if {$aCode >= 0xD800 && $aCode <= 0xDBFF} {
        set aNext2 [string range $theStr $aIdx [expr {$aIdx + 1}]]
        if {$aNext2 eq "\\u"} {
          set aHex2 [string range $theStr [expr {$aIdx + 2}] [expr {$aIdx + 5}]]
          if {[string length $aHex2] == 4 && [string is xdigit $aHex2]} {
            set aCode2 [scan $aHex2 %x]
            if {$aCode2 >= 0xDC00 && $aCode2 <= 0xDFFF} {
              set aCode [expr {0x10000 + (($aCode - 0xD800) << 10) + ($aCode2 - 0xDC00)}]
              incr aIdx 6
            }
          }
        }
      }
      if {$aCode > 0xFFFF} {
        # emit as a UTF-16 surrogate pair; Tcl_UniChar is 16-bit
        set aCode [expr {$aCode - 0x10000}]
        append aRes [format %c [expr {0xD800 + ($aCode >> 10)}]]
        append aRes [format %c [expr {0xDC00 + ($aCode & 0x3FF)}]]
      } else {
        append aRes [format %c $aCode]
      }
    } else {
      return -code error [JsonCommands::formatError "invalid escape sequence" $theStr $aIdx]
    }
  }
}

proc JsonCommands::parseNumber {theStr theIdxVar} {
  upvar 1 $theIdxVar aIdx
  set aLen [string length $theStr]
  set aStart $aIdx
  if {[string index $theStr $aIdx] eq "-"} { incr aIdx }
  while {$aIdx < $aLen && [string is digit [string index $theStr $aIdx]]} { incr aIdx }
  if {$aIdx < $aLen && [string index $theStr $aIdx] eq "."} {
    incr aIdx
    while {$aIdx < $aLen && [string is digit [string index $theStr $aIdx]]} { incr aIdx }
  }
  if {$aIdx < $aLen && [string index $theStr $aIdx] in {"e" "E"}} {
    incr aIdx
    if {$aIdx < $aLen && [string index $theStr $aIdx] in {"+" "-"}} { incr aIdx }
    while {$aIdx < $aLen && [string is digit [string index $theStr $aIdx]]} { incr aIdx }
  }
  set aNum [string range $theStr $aStart [expr {$aIdx - 1}]]
  if {![string is double -strict $aNum]} {
    return -code error [JsonCommands::formatError "invalid number" $theStr $aStart]
  }
  return $aNum
}

proc JsonCommands::parseLiteral {theStr theIdxVar} {
  upvar 1 $theIdxVar aIdx
  foreach aLit {true false null} {
    if {[string range $theStr $aIdx [expr {$aIdx + [string length $aLit] - 1}]] eq $aLit} {
      incr aIdx [string length $aLit]
      return $aLit
    }
  }
  return -code error [JsonCommands::formatError "invalid literal" $theStr $aIdx]
}

# Parse JSON text into the tagged structure.
proc JsonCommands::parseRoot {theJsonText} {
  variable myDuplicates
  set myDuplicates {}
  set aIdx 0
  set aTagged [JsonCommands::parseJson $theJsonText aIdx]
  JsonCommands::skipWhitespace $theJsonText aIdx
  if {$aIdx < [string length $theJsonText]} {
    return -code error [JsonCommands::formatError "trailing data after JSON value" $theJsonText $aIdx]
  }
  if {[llength $myDuplicates] > 0} {
    #set aCounts [dict create]
    #foreach aKey $myDuplicates { dict incr aCounts $aKey }
    #set aParts {}
    #dict for {aKey aNb} $aCounts { lappend aParts "$aKey x[expr {$aNb + 1}]" }
    #puts stderr "Warning: duplicate object keys: [join $aParts ", "]"
  }
  return $aTagged
}

# Object payload values are a single tagged pair, or a "multi" wrapper holding the list of tagged pairs for a duplicated key.
proc JsonCommands::repsOf {theTagged} {
  if {[lindex $theTagged 0] eq "multi"} { return [lindex $theTagged 1] }
  return [list $theTagged]
}

proc JsonCommands::quoteString {theStr} {
  set aMap [list "\"" "\\\"" "\\" "\\\\" "\n" "\\n" "\r" "\\r" "\t" "\\t" "\b" "\\b" "\f" "\\f"]
  return "\"[string map $aMap $theStr]\""
}

proc JsonCommands::serialize {theTagged} {
  lassign $theTagged aType aPayload
  switch -- $aType {
    object {
      set aRes "\{"
      set isFirst 1
      dict for {aKey aValue} $aPayload {
        foreach aRep [JsonCommands::repsOf $aValue] {
          if {!$isFirst} { append aRes "," }
          append aRes [quoteString $aKey] ":" [serialize $aRep]
          set isFirst 0
        }
      }
      append aRes "\}"
      return $aRes
    }
    array {
      set aRes "\["
      set isFirst 1
      foreach aValue $aPayload {
        if {!$isFirst} { append aRes "," }
        append aRes [serialize $aValue]
        set isFirst 0
      }
      append aRes "\]"
      return $aRes
    }
    string { return [quoteString $aPayload] }
    default { return $aPayload }
  }
}

proc JsonCommands::joinPath {thePrefix theKey} {
  if {$thePrefix eq ""} { return $theKey }
  if {[string index $theKey 0] eq "\["} { return "$thePrefix$theKey" }
  return "$thePrefix.$theKey"
}

# Map every key path of the document to the list of tagged values at that path.
proc JsonCommands::collectPaths {theTagged thePrefix theMapVar} {
  upvar 1 $theMapVar aMap
  lassign $theTagged aType aPayload
  switch -- $aType {
    object {
      dict for {aKey aValue} $aPayload {
        set aPath [JsonCommands::joinPath $thePrefix $aKey]
        foreach aRep [JsonCommands::repsOf $aValue] {
          lappend aMap($aPath) $aRep
          collectPaths $aRep $aPath aMap
        }
      }
    }
    array {
      set anIdx 0
      foreach aValue $aPayload {
        set aPath [JsonCommands::joinPath $thePrefix "\[$anIdx\]"]
        lappend aMap($aPath) $aValue
        collectPaths $aValue $aPath aMap
        incr anIdx
      }
    }
  }
}

# Element-wise equality of two lists of tagged values.
proc JsonCommands::areSameListsByValue {theListA theListB} {
  if {[llength $theListA] != [llength $theListB]} { return 0 }
  foreach aValueA $theListA aValueB $theListB {
    if {![areSameValues $aValueA $aValueB]} { return 0 }
  }
  return 1
}

# Structural equality of two tagged values: types and payloads must match, object members are compared as unordered maps.
proc JsonCommands::areSameValues {theA theB} {
  if {$theA eq $theB} { return 1 }
  lassign $theA aTypeA aPayloadA
  lassign $theB aTypeB aPayloadB
  if {$aTypeA ne $aTypeB} { return 0 }
  switch -- $aTypeA {
    object {
      if {[dict size $aPayloadA] != [dict size $aPayloadB]} { return 0 }
      dict for {aKey aValue} $aPayloadA {
        if {![dict exists $aPayloadB $aKey]} { return 0 }
        if {![JsonCommands::areSameListsByValue [JsonCommands::repsOf $aValue] [JsonCommands::repsOf [dict get $aPayloadB $aKey]]]} { return 0 }
      }
      return 1
    }
    array {
      if {[llength $aPayloadA] != [llength $aPayloadB]} { return 0 }
      foreach aValueA $aPayloadA aValueB $aPayloadB {
        if {![areSameValues $aValueA $aValueB]} { return 0 }
      }
      return 1
    }
  }
  return [string equal $aPayloadA $aPayloadB]
}

# Compare two path maps; returns dict path -> match (both documents hold equal values),
# mod (both hold different values), onlyA / onlyB (no counterpart key in the other document).
proc JsonCommands::diffMaps {theMapAName theMapBName} {
  upvar 1 $theMapAName aMapA $theMapBName aMapB
  set aRes [dict create]
  foreach aPath [array names aMapA] {
    if {[info exists aMapB($aPath)]} {
      dict set aRes $aPath [expr {[JsonCommands::areSameListsByValue $aMapA($aPath) $aMapB($aPath)] ? "match" : "mod"}]
    } else {
      dict set aRes $aPath "onlyA"
    }
  }
  foreach aPath [array names aMapB] {
    if {![info exists aMapA($aPath)]} { dict set aRes $aPath "onlyB" }
  }
  return $aRes
}

# Set color to the tree rows by diff status.
proc JsonCommands::markDiff {theTree theDiffMap} {
  foreach anItem [getAllItems $theTree] {
    set aPath [JsonCommands::pathOf $theTree $anItem]
    if {$aPath eq "" || ![dict exists $theDiffMap $aPath]} { continue }
    set aStatus [dict get $theDiffMap $aPath]
    if {$aStatus eq "match"} { continue }
    if {$aStatus eq "mod"} {
      $theTree item $anItem -tags [list {*}[$theTree item $anItem -tags] diffmod]
    } else {
      $theTree item $anItem -tags [list {*}[$theTree item $anItem -tags] diffonly]
    }
  }
}

# Recompute the compare-mode diff.
proc JsonCommands::markCompare {theTree1 theTree2} {
  variable myItems
  foreach aTree [list $theTree1 $theTree2] {
    foreach anItem [getAllItems $aTree] {
      set aTags {}
      foreach aTag [$aTree item $anItem -tags] {
        if {$aTag ni {"diffmod" "diffonly"}} { lappend aTags $aTag }
      }
      $aTree item $anItem -tags $aTags
    }
  }
  set aRoot1 [lindex [$theTree1 children {}] 0]
  set aRoot2 [lindex [$theTree2 children {}] 0]
  if {[dict exists $myItems $theTree1 $aRoot1] && [dict exists $myItems $theTree2 $aRoot2]} {
    JsonCommands::collectPaths [dict get $myItems $theTree1 $aRoot1] "" aMapA
    JsonCommands::collectPaths [dict get $myItems $theTree2 $aRoot2] "" aMapB
    set aDiff [JsonCommands::diffMaps aMapA aMapB]
    foreach aTree [list $theTree1 $theTree2] { JsonCommands::markDiff $aTree $aDiff }
  }
}

# Refresh the diff marks of the compare view containing the given tree.
proc JsonCommands::refreshDiff {theTree} {
  set aWin [winfo toplevel $theTree]
  if {[winfo exists $aWin.pw.pane1.body.tree] && [winfo exists $aWin.pw.pane2.body.tree]} {
    JsonCommands::markCompare $aWin.pw.pane1.body.tree $aWin.pw.pane2.body.tree
  }
}

# Inser item into tree widget.
proc JsonCommands::insertItem {theTree theParent theLabel theTagged theDepth {theTags {}}} {
  variable myItems
  lassign $theTagged aType aPayload
  switch -- $aType {
    object {
      set aNbRows 0
      dict for {aKey aValue} $aPayload { incr aNbRows [llength [JsonCommands::repsOf $aValue]] }
      set anItem [$theTree insert $theParent end -text $theLabel \
        -open [expr {$theDepth < 2 ? 1 : 0}] \
        -values [list "object ($aNbRows)"] \
        -tags [list container {*}$theTags]]
      dict for {aKey aValue} $aPayload {
        set aKeyTags {}
        if {[llength [JsonCommands::repsOf $aValue]] > 1} { set aKeyTags [list dupe] }
        foreach aRep [JsonCommands::repsOf $aValue] {
          JsonCommands::insertItem $theTree $anItem $aKey $aRep [expr {$theDepth + 1}] $aKeyTags
        }
      }
    }
    array {
      set anItem [$theTree insert $theParent end -text $theLabel \
        -open [expr {$theDepth < 2 ? 1 : 0}] \
        -values [list "array ([llength $aPayload])"] \
        -tags [list container {*}$theTags]]
      set anIdx 0
      foreach aValue $aPayload {
        JsonCommands::insertItem $theTree $anItem "\[$anIdx\]" $aValue [expr {$theDepth + 1}]
        incr anIdx
      }
    }
    default {
      set anItem [$theTree insert $theParent end -text $theLabel -values [list $aPayload] -tags $theTags]
    }
  }
  dict set myItems $theTree $anItem $theTagged
  return $anItem
}

proc JsonCommands::getSelectedItem {theTree} {
  set aSel [$theTree selection]
  if {[llength $aSel] == 0} { return "" }
  return [lindex $aSel 0]
}

proc JsonCommands::copyToClipboard {theText} {
  clipboard clear
  clipboard append -format TEXT -- $theText
}

proc JsonCommands::getTextValue {theTagged} {
  lassign $theTagged aType aPayload
  if {$aType in {"string" "number" "literal"}} { return $aPayload }
  return [serialize $theTagged]
}

proc JsonCommands::doCopyValue {theTree} {
  variable myItems
  set anItem [JsonCommands::getSelectedItem $theTree]
  if {$anItem eq "" || ![dict exists $myItems $theTree $anItem]} { return }
  JsonCommands::copyToClipboard [JsonCommands::getTextValue [dict get $myItems $theTree $anItem]]
}

proc JsonCommands::doCopyKey {theTree} {
  set anItem [JsonCommands::getSelectedItem $theTree]
  if {$anItem eq ""} { return }
  JsonCommands::copyToClipboard [$theTree item $anItem -text]
}

proc JsonCommands::pathOf {theTree theItem} {
  set aParts {}
  while {$theItem ne ""} {
    lappend aParts [$theTree item $theItem -text]
    set theItem [$theTree parent $theItem]
  }
  # drop the synthetic viewer root node (the topmost part); a real key
  # named "root" at a nested level is kept
  set aParts [lrange [lreverse $aParts] 1 end]
  set aPath ""
  foreach aPart $aParts {
    if {[string index $aPart 0] eq "\["} {
      append aPath $aPart
    } else {
      if {$aPath ne ""} { append aPath "." }
      append aPath $aPart
    }
  }
  return $aPath
}

proc JsonCommands::doCopyPath {theTree} {
  set anItem [JsonCommands::getSelectedItem $theTree]
  if {$anItem eq ""} { return }
  JsonCommands::copyToClipboard [JsonCommands::pathOf $theTree $anItem]
}

proc JsonCommands::doCopyJson {theTree} {
  variable myItems
  set anItem [JsonCommands::getSelectedItem $theTree]
  if {$anItem eq ""} {
    # nothing selected - fall back to the whole document (root node)
    set aKids [$theTree children {}]
    if {[llength $aKids] == 0} { return }
    set anItem [lindex $aKids 0]
  }
  if {![dict exists $myItems $theTree $anItem]} { return }
  JsonCommands::copyToClipboard [serialize [dict get $myItems $theTree $anItem]]
}

proc JsonCommands::doPasteJson {theTree} {
  variable myItems
  if {[catch {clipboard get} aText]} {
    tk_messageBox -icon warning -type ok -parent [winfo toplevel $theTree] \
      -message "Clipboard does not contain text"
    return
  }
  if {[catch {JsonCommands::parseRoot $aText} aTagged anOpts]} {
    set aMsg [lindex [split [dict get $anOpts -errorinfo] "\n"] 0]
    tk_messageBox -icon error -type ok -parent [winfo toplevel $theTree] \
      -message "Failed to parse clipboard JSON:\n$aMsg"
    return
  }
  $theTree delete [$theTree children {}]
  dict unset myItems $theTree
  JsonCommands::insertItem $theTree "" "root" $aTagged 0
  JsonCommands::refreshDiff $theTree
}

proc JsonCommands::getAllItems {theTree {theParent ""}} {
  set aResult {}
  foreach anItem [$theTree children $theParent] {
    lappend aResult $anItem {*}[getAllItems $theTree $anItem]
  }
  return $aResult
}

proc JsonCommands::doExpandAll {theTree {theOpen 1}} {
  foreach anItem [getAllItems $theTree] {
    $theTree item $anItem -open $theOpen
  }
}

# Re-interpret edited text as a JSON scalar, like the Paste button input.
proc JsonCommands::scalarTagged {theText} {
  if {$theText in {"true" "false" "null"}} { return [list literal $theText] }
  if {[string is double -strict $theText]} { return [list number $theText] }
  return [list string $theText]
}

proc JsonCommands::doEditLeaf {theTree {theItem ""}} {
  variable myItems
  if {$theItem eq ""} { set theItem [JsonCommands::getSelectedItem $theTree] }
  if {$theItem eq "" || ![dict exists $myItems $theTree $theItem]} { return }
  lassign [dict get $myItems $theTree $theItem] aType aPayload
  if {$aType in {"object" "array"}} { return }
  $theTree see $theItem
  update ; # realize the window so that bbox() returns coordinates
  set aBbox [$theTree bbox $theItem value]
  if {[llength $aBbox] != 4} { return }
  if {[winfo exists $theTree.edit]} { destroy $theTree.edit }
  ttk::entry $theTree.edit
  place $theTree.edit -in $theTree -x [lindex $aBbox 0] -y [lindex $aBbox 1] \
                      -width [lindex $aBbox 2] -height [lindex $aBbox 3]
  $theTree.edit insert 0 $aPayload
  $theTree.edit selection range 0 end
  focus -force $theTree.edit
  bind $theTree.edit <Return>   [list JsonCommands::commitLeaf $theTree $theItem $theTree.edit 1]
  bind $theTree.edit <Escape>   [list destroy $theTree.edit]
  bind $theTree.edit <FocusOut> [list JsonCommands::commitLeaf $theTree $theItem $theTree.edit 0]

  # handle virtual keys on Windows
  if {$::tcl_platform(platform) eq "windows"} {
    bind $theTree.edit <Control-KeyPress> {
      switch -- %k {
        67 { event generate %W <<Copy>>  ; break }
        88 { event generate %W <<Cut>>   ; break }
        86 { event generate %W <<Paste>> ; break }
      }
    }
  }
}

# Ordinal of an item among its same-labelled siblings.
proc JsonCommands::duplicateOrdinal {theTree theItem} {
  set aLabel [$theTree item $theItem -text]
  set anOrd 0
  foreach aSibling [$theTree children [$theTree parent $theItem]] {
    if {$aSibling eq $theItem} { break }
    if {[$theTree item $aSibling -text] eq $aLabel} { incr anOrd }
  }
  return $anOrd
}

proc JsonCommands::commitLeaf {theTree theItem theEntry theToRefocus} {
  variable myItems
  if {![winfo exists $theEntry]} { return }
  set aText [$theEntry get]
  destroy $theEntry
  if {![dict exists $myItems $theTree $theItem]} {
    if {$theToRefocus} { focus $theTree }
    return
  }
  set aTagged [JsonCommands::scalarTagged $aText]
  dict set myItems $theTree $theItem $aTagged
  $theTree item $theItem -values [list [lindex $aTagged 1]]
  # container payloads embed their children, so propagate the new value up
  set aChild $theItem
  set aParent [$theTree parent $aChild]
  while {$aParent ne "" && [dict exists $myItems $theTree $aParent]} {
    set aLabel [$theTree item $aChild -text]
    lassign [dict get $myItems $theTree $aParent] aType aPayload
    if {$aType eq "object"} {
      set aCurVal [dict get $aPayload $aLabel]
      if {[lindex $aCurVal 0] eq "multi"} {
        # duplicated key: replace only this occurrence
        set aReps [lindex $aCurVal 1]
        set anOrd [JsonCommands::duplicateOrdinal $theTree $aChild]
        if {$anOrd < [llength $aReps]} {
          lset aReps $anOrd $aTagged
          set aCurVal [list multi $aReps]
        } else {
          set aCurVal $aTagged
        }
      } else {
        set aCurVal $aTagged
      }
      dict set aPayload $aLabel $aCurVal
    } elseif {$aType eq "array"} {
      set anIdx [string range $aLabel 1 end-1]
      if {![string is integer -strict $anIdx] || $anIdx < 0 || $anIdx >= [llength $aPayload]} { break }
      lset aPayload $anIdx $aTagged
    } else {
      break
    }
    set aTagged [list $aType $aPayload]
    dict set myItems $theTree $aParent $aTagged
    set aChild $aParent
    set aParent [$theTree parent $aChild]
  }
  JsonCommands::refreshDiff $theTree
  if {$theToRefocus} { focus $theTree }
}

proc JsonCommands::doToggleItem {theTree theX theY} {
  set anItem [$theTree identify item $theX $theY]
  if {$anItem eq ""} { return }
  if {[llength [$theTree children $anItem]] == 0} {
    JsonCommands::doEditLeaf $theTree $anItem
    return
  }
  $theTree item $anItem -open [expr {![$theTree item $anItem -open]}]
}

proc JsonCommands::doRightClick {theTree theX theY theScreenX theScreenY} {
  set anItem [$theTree identify item $theX $theY]
  if {$anItem ne ""} {
    $theTree selection set $anItem
    $theTree focus $anItem
  }
  catch {$theTree.menu tk_popup $theScreenX $theScreenY}
}

proc JsonCommands::doCleanup {theTree} {
  variable myItems
  if {[dict exists $myItems $theTree]} {
    dict unset myItems $theTree
  }
}

# Build the tree widget inside the given frame, insert the root value, and return the tree path.
proc JsonCommands::paneFrame {theFrame theTagged} {
  set aTree [ttk::treeview $theFrame.tree -columns value -show {tree headings} -selectmode browse]
  $aTree heading #0 -text Key
  $aTree heading value -text Value
  $aTree column #0 -width 280 -stretch true
  $aTree column value -width 440 -stretch true
  ttk::scrollbar $theFrame.ys -command [list $aTree yview]
  ttk::scrollbar $theFrame.xs -orient horizontal -command [list $aTree xview]
  $aTree configure -yscrollcommand [list $theFrame.ys set] -xscrollcommand [list $theFrame.xs set]
  # pack, not grid: DRAWEXE overrides "grid" with its own 2D viewer command,
  # which fails with an empty error message
  pack $theFrame.ys -side right -fill y
  pack $theFrame.xs -side bottom -fill x
  pack $theFrame.tree -side top -fill both -expand true
  $aTree tag configure container -foreground #666666
  # do not highlight duplicated keys, as they are common from dumpjson in OCCT
  #$aTree tag configure dupe -foreground #B22222
  # compare-mode diff colors: no counterpart key / different value
  $aTree tag configure diffonly -foreground #B22222
  $aTree tag configure diffmod -foreground #B8860B

  JsonCommands::insertItem $aTree "" "root" $theTagged 0

  set aMenu [menu $aTree.menu -tearoff 0]
  $aMenu add command -label "Edit value"          -command [list JsonCommands::doEditLeaf  $aTree]
  $aMenu add command -label "Copy value (Ctrl+C)" -command [list JsonCommands::doCopyValue $aTree]
  $aMenu add command -label "Copy key"            -command [list JsonCommands::doCopyKey   $aTree]
  $aMenu add command -label "Copy path"           -command [list JsonCommands::doCopyPath  $aTree]
  $aMenu add command -label "Copy JSON"           -command [list JsonCommands::doCopyJson  $aTree]
  $aMenu add separator
  $aMenu add command -label "Expand all"          -command [list JsonCommands::doExpandAll $aTree 1]
  $aMenu add command -label "Collapse all"        -command [list JsonCommands::doExpandAll $aTree 0]

  bind $aTree <Double-1>  [list JsonCommands::doToggleItem %W %x %y]
  bind $aTree <Button-3>  [list JsonCommands::doRightClick %W %x %y %X %Y]

  bind $aTree <<Copy>>    [list JsonCommands::doCopyValue %W]
  if {$::tcl_platform(platform) eq "windows"} {
    bind $aTree <Control-KeyPress> {
      switch -- %k {
        67 { event generate %W <<Copy>> ; break }
      }
    }
  }
  bind $aTree <F2>        [list JsonCommands::doEditLeaf %W]
  bind $aTree <Destroy>   [list JsonCommands::doCleanup %W]

  return $aTree
}

# Create the new viewer window path or returns existing one.
proc JsonCommands::acquireWindow {theIsNew theGeometry} {
  variable myWinIds
  if {$theIsNew} {
    set aWin .jsonview[incr myWinIds]
    while {[winfo exists $aWin]} { set aWin .jsonview[incr myWinIds] }
    toplevel $aWin
    wm geometry $aWin $theGeometry
  } else {
    set aWin .jsonview
    if {[winfo exists $aWin]} {
      foreach aChild [winfo children $aWin] { destroy $aChild }
      wm deiconify $aWin
      raise $aWin
    } else {
      toplevel $aWin
      wm geometry $aWin $theGeometry
    }
  }
  return $aWin
}

# Show a viewer window for parsed JSON.
proc JsonCommands::showData {theTagged {theTitle "JSON viewer"} {theIsNew 0} {theFocus 1}} {
  set aWin [JsonCommands::acquireWindow $theIsNew 900x620]
  wm title $aWin $theTitle

  set aFrame [ttk::frame $aWin.f -padding 6]
  pack $aFrame -fill both -expand true

  # the button row is packed first (bottom) so that it stays below the
  # horizontal scrollbar and survives window shrinking
  set aBtnFrame [ttk::frame $aFrame.btn]
  ttk::button $aBtnFrame.expand   -text "Expand all"      -command [list JsonCommands::doExpandAll $aFrame.tree 1]
  ttk::button $aBtnFrame.collapse -text "Collapse all"    -command [list JsonCommands::doExpandAll $aFrame.tree 0]
  ttk::button $aBtnFrame.copy     -text "Copy JSON"       -command [list JsonCommands::doCopyJson  $aFrame.tree]
  ttk::button $aBtnFrame.paste    -text "Paste JSON"      -command [list JsonCommands::doPasteJson $aFrame.tree]
  ttk::button $aBtnFrame.close    -text "Close"           -command [list destroy $aWin]
  pack $aBtnFrame.expand $aBtnFrame.collapse $aBtnFrame.copy $aBtnFrame.paste -side left -padx 3
  pack $aBtnFrame.close -side right -padx 3
  pack $aBtnFrame -side bottom -fill x -pady {6 0}

  set aTree [JsonCommands::paneFrame $aFrame $theTagged]
  if {$theFocus} { focus $aTree }

  return $aWin
}

# Fill toplevel window with two tree side by side panes.
proc JsonCommands::fillCompare {theWin theTagged1 theLabel1 theTagged2 theLabel2 {theFocus 1}} {
  set aWinBtns [ttk::frame $theWin.wbtn]
  ttk::button $aWinBtns.close -text "Close" -command [list destroy $theWin]
  pack $aWinBtns.close -side right -padx 6
  pack $aWinBtns -side bottom -fill x -pady {0 6}

  set aPaned [ttk::panedwindow $theWin.pw -orient horizontal]
  pack $aPaned -fill both -expand true
  set aFirst ""
  set aTrees {}
  foreach aSpec [list [list pane1 $theTagged1 $theLabel1] [list pane2 $theTagged2 $theLabel2]] {
    lassign $aSpec aPaneName aTagged aLabel
    set aPane [ttk::frame $aPaned.$aPaneName -padding 6 -width 600]
    $aPaned add $aPane -weight 1
    ttk::label $aPane.title -text $aLabel -anchor w
    ttk::frame $aPane.body
    set aTree [JsonCommands::paneFrame $aPane.body $aTagged]
    lappend aTrees $aTree
    set aBtnFrame [ttk::frame $aPane.btn]
    ttk::button $aBtnFrame.expand   -text "Expand all"   -command [list JsonCommands::doExpandAll $aTree 1]
    ttk::button $aBtnFrame.collapse -text "Collapse all" -command [list JsonCommands::doExpandAll $aTree 0]
    ttk::button $aBtnFrame.copy     -text "Copy JSON"    -command [list JsonCommands::doCopyJson  $aTree]
    ttk::button $aBtnFrame.paste    -text "Paste JSON"   -command [list JsonCommands::doPasteJson $aTree]
    pack $aBtnFrame.expand $aBtnFrame.collapse $aBtnFrame.copy $aBtnFrame.paste -side left -padx 3
    pack $aPane.btn   -side bottom -fill x -pady {6 0}
    pack $aPane.title -side top -fill x
    pack $aPane.body  -side top -fill both -expand true
    if {$aFirst eq ""} { set aFirst $aTree }
  }
  JsonCommands::markCompare [lindex $aTrees 0] [lindex $aTrees 1]
  if {$theFocus} { focus $aFirst }
}

# Load Tk on demand.
proc JsonCommands::loadTk {} {
  variable myIsTkLoaded
  if {$myIsTkLoaded} { return }
  package require Tk
  set myIsTkLoaded 1
  # register extra aliases for copy-paste hot-keys
  if {[llength [info commands event]]} {
    event add <<Copy>>  <Control-Key-Cyrillic_es>  <Control-Lock-Key-Cyrillic_ES>
    event add <<Cut>>   <Control-Key-Cyrillic_che> <Control-Lock-Key-Cyrillic_CHE>
    event add <<Paste>> <Control-Key-Cyrillic_em>  <Control-Lock-Key-Cyrillic_EM>
  }
}

# Register DRAW command.
if {[llength [info commands help]]} {
  help jsondiff {
jsondiff jsonText1 [-title Name] [jsonText2 [-title2 Name]] [-validate]
         [-new|-nonew]=-nonew [-focus|-nofocus]=-focus
Shows the given pair of JSON strings in GUI widget.
 -title    the name of the first  JSON;
 -title2   the name of the second JSON;
 -new      always create a new JSON viewer;
 -nonew    reuse an existing JSON viewer, if it exists;
 -validate validates JSON text without displaying a window;
 -focus    switch input focus to JSON viewer;
 -nofocus  do not change input focus.
  } "DRAW Variables management"
  help checkjson {
checkjson jsonText : validates JSON string and raises Tcl exception in case of error.
  } "DRAW Variables management"
}
proc jsondiff {args} {
  set aJson1 ""
  set aJson2 ""
  set aTitle1 ""
  set aTitle2 ""
  set aHave1 0
  set aHave2 0
  set isNew 0
  set toFocus 1
  set toValidate 0
  while {[llength $args] > 0} {
    set anArg [lindex $args 0]
    set args [lrange $args 1 end]
    switch -exact -- $anArg {
      -new {
        set isNew 1
      }
      -nonew {
        set isNew 0
      }
      -focus {
        set toFocus 1
      }
      -nofocus {
        set toFocus 0
      }
      -validate {
        set toValidate 1
      }
      -title1 - -title {
        if {[llength $args] < 1} {
          return -code error "Syntax error at '-title'"
        }
        set aTitle1 [lindex $args 0]
        set args [lrange $args 1 end]
      }
      -title2 {
        if {[llength $args] < 1} {
          return -code error "Syntax error at '-title2'"
        }
        set aTitle2 [lindex $args 0]
        set args [lrange $args 1 end]
      }
      default {
        if {!$aHave1 && [string index $anArg 0] != "-"} {
          set aJson1 $anArg
          set aHave1 1
        } elseif {!$aHave2 && [string index $anArg 0] != "-"} {
          set aJson2 $anArg
          set aHave2 1
        } else {
          return -code error "Syntax error at '$anArg'"
        }
      }
    }
  }
  if {!$aHave1}                   { return -code error "Syntax error: wrong number of arguments" }
  if {$aTitle2 != "" && !$aHave2} { return -code error "Syntax error: wrong number of arguments" }

  set aParsed1 [JsonCommands::parseRoot $aJson1]
  set aParsed2 {}
  if {$aHave2} {
    set aParsed2 [JsonCommands::parseRoot $aJson2]
  }
  if {$toValidate} {
    puts "JSON document is valid"
    return ""
  }

  JsonCommands::loadTk
  if {!$aHave2} {
    if {$aTitle1 == ""} { set aTitle1 "JSON viewer" }
    return [JsonCommands::showData $aParsed1 $aTitle1 $isNew $toFocus]
  }
  if {$aTitle1 == ""} { set aTitle1 "JSON A" }
  if {$aTitle2 == ""} { set aTitle2 "JSON B" }

  set aWin [JsonCommands::acquireWindow $isNew 1240x620]
  wm title $aWin "$aTitle1 | $aTitle2"
  JsonCommands::fillCompare $aWin $aParsed1 $aTitle1 $aParsed2 $aTitle2 $toFocus
  return $aWin
}

interp alias {} showjson {} jsondiff
proc checkjson {theJson} {
  set aParsed [JsonCommands::parseRoot $theJson]
  puts "JSON document is valid"
  return ""
}
