# Summary

<!-- What does this pull request change? -->

# Reason and motivation

<!-- Why is this change needed? What problem does it solve? -->

# Related issues

<!-- Link issues, e.g. "Fixes #123" or "Related to #456". -->

# Tests performed

<!-- List the commands and manual checks you ran. -->

```bash
cmake --build build --parallel
RME_CLI_BIN="$PWD/build/rmodel" ctest --test-dir build --output-on-failure
```

# Documentation updated

- [ ] Yes
- [ ] No

<!-- If yes, list the updated files. If no, explain why. -->

# Screenshots

<!-- Required for UI changes; otherwise remove this section. -->

# Possible backwards compatibility issues

<!-- API, file format, CLI flags, behavior changes. Write "None" if not applicable. -->

# Checklist

- [ ] The code builds with the documented CMake configuration.
- [ ] Tests pass locally.
- [ ] No secrets, machine-specific paths or build artifacts are included.
- [ ] Documentation is updated where needed.
