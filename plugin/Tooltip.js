// Monitor output is untrusted. Keep tooltips bounded and inert even on shells
// whose tooltip component interprets rich text.
function accounts(value) {
  if (!Array.isArray(value) || value.length > 16) return []
  var result = []
  for (var i = 0; i < value.length; ++i) {
    var item = value[i]
    if (!item || typeof item.username !== "string" || !item.username.length || item.username.length > 1024 ||
        typeof item.unread !== "number" || !Number.isInteger(item.unread) || item.unread < 1 || item.unread > 9999999999) continue
    var name = item.username.slice(0, 256).replace(/[\x00-\x1f\x7f-\x9f\u2028\u2029]/g, " ")
      .replace(/</g, "‹").replace(/>/g, "›")
    result.push(name + " (" + item.unread + ")")
  }
  return result
}

function text(status, hasUnread, lines, header, unread, partial, authError, error, open) {
  if (status === "auth_error") return authError
  if (status === "error") return error
  var summary = hasUnread ? (lines.length ? header + "\n" + lines.join("\n") : unread) : open
  return status === "partial" ? (hasUnread ? partial + "\n" + summary : partial) : summary
}
