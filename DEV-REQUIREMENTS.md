# Development Requirements

**Scope:** All development across the project by any contributor
**Applicability:** Mandatory for every implementation pass, without exception unless explicitly authorised

---

## 1. Purpose

This document defines the mandatory engineering standards and development procedures that must be followed during every implementation pass.

Its purpose is to minimise implementation failures, regressions, incomplete work, undocumented changes and unsupported claims of functionality.

Development must be conducted through small, controlled and verifiable milestones. Each milestone must have a clearly defined objective, implementation plan, acceptance criteria, tests and evidence.

The objective is not simply to produce code that appears to work. The objective is to produce a working, tested, documented and reproducible result.

These requirements apply to:

- New features.
- Bug fixes.
- Refactoring.
- Performance improvements.
- Architecture changes.
- Dependency changes.
- Build-system changes.
- Documentation changes.
- Infrastructure and deployment changes.

No implementation pass is exempt by virtue of being small.

## 2. Mandatory development principles

### 2.1 Incremental implementation

Development must proceed through small, independently verifiable milestones.

Developers must not attempt to implement large collections of unrelated functionality in a single pass.

Each milestone must:

1. Have a specific objective.
2. Have an agreed implementation scope.
3. Identify relevant dependencies.
4. Define expected behaviour.
5. Define acceptance criteria.
6. Include an appropriate testing plan.
7. Produce a working build.
8. Produce documented evidence.
9. Be completed before being treated as the next milestone's foundation.

If a milestone reveals a problem with an earlier implementation, that problem must be addressed before building further functionality on top of it.

### 2.2 Design before implementation

Implementation must not begin on an inadequately understood requirement.

Before writing code, developers must establish:

- What is being implemented.
- Why it is required.
- Which existing components are affected.
- How the implementation should interact with the existing architecture.
- What assumptions are being made.
- What could fail.
- How success will be tested.

For substantial changes, an implementation plan or technical design must be written before coding begins.

Ambiguities that materially affect architecture, behaviour or correctness must be resolved rather than silently guessed.

### 2.3 Evidence-based development

All claims about functionality, correctness and performance must be supported by actual implementation and test evidence.

Developers must not:

- Claim a feature works without testing it.
- Claim a test passed when it was not executed.
- Invent benchmark results.
- Substitute expected output for observed output.
- Ignore failing tests without investigating them.
- Treat successful compilation as proof of functional correctness.
- Treat a visually convincing demonstration as proof of backend correctness.

Where a requirement cannot be verified, its status must be explicitly recorded.

### 2.4 Minimise unnecessary complexity

Implementations should be as simple as reasonably possible while satisfying the requirements.

Developers must avoid:

- Unnecessary abstractions.
- Premature optimisation.
- Duplicated functionality.
- Unjustified dependencies.
- Unnecessary architectural rewrites.
- Unrelated changes bundled into a milestone.

Existing working functionality must not be broken merely to accommodate an unrelated improvement.

---

## 3. Language and coding standards

### 3.1 Standard Australian English

Standard Australian English must be used wherever applicable.

This includes:

- Source-code comments.
- Function, method, variable and namespace names.
- Class and type definitions.
- Documentation.
- Error messages.
- User-facing interface text.
- Commit and change summaries.

Use Australian spelling conventions, including examples such as:

| Preferred | Avoid |
|---|---|
| colour | color |
| behaviour | behavior |
| initialise | initialize |
| analyse | analyze |
| organisation | organization |
| centre | center |
| serialise | serialize |

This requirement applies wherever the programming language and existing project conventions permit it.

External APIs, standard-library identifiers, protocol specifications and third-party interfaces must retain their required spelling and naming.

### 3.2 Consistent naming

Naming must be descriptive, consistent and appropriate to the language.

Developers should avoid:

- Ambiguous abbreviations.
- Unexplained acronyms.
- Single-letter identifiers outside conventional contexts.
- Misleading function names.
- Names that obscure a component's responsibility.

Public interfaces must be documented.

### 3.3 Code quality

Code must:

- Have a clearly defined responsibility.
- Handle invalid input safely.
- Handle errors explicitly.
- Avoid undefined or unintended behaviour.
- Avoid unnecessary duplication.
- Follow the established project formatting conventions.
- Include comments where non-obvious behaviour requires explanation.

Comments must explain intent, constraints or non-obvious implementation details. They must not merely repeat the code.

### 3.4 Dependencies

New dependencies must be justified.

Before introducing a dependency, developers must consider:

- Whether the functionality already exists in the project.
- Whether the dependency is actively maintained.
- Its licensing.
- Its security implications.
- Its runtime and build requirements.
- Its impact on portability.
- Whether it introduces unnecessary complexity.

Dependency versions must be controlled and reproducible.

---

## 4. Testing requirements

Testing is mandatory throughout development, not something performed only at the end.

### 4.1 Iterative testing

Developers must conduct tests periodically during implementation.

A typical development cycle should be:

1. Implement a small change.
2. Build the affected component.
3. Run relevant unit tests.
4. Run integration tests where applicable.
5. Inspect the results.
6. Correct discovered problems.
7. Repeat until the change behaves as intended.

Testing must occur frequently enough that failures can be attributed to a relatively small set of changes.

A large collection of untested changes must not accumulate before the first test run.

### 4.2 Testing levels

Testing should include the applicable levels below.

| Test level | Purpose |
|---|---|
| Static checks | Identify formatting, type, linting and other detectable code problems |
| Unit tests | Verify individual functions and components |
| Integration tests | Verify communication and behaviour between components |
| Regression tests | Ensure existing functionality remains operational |
| System tests | Verify the integrated application |
| Performance tests | Measure resource usage, throughput and latency |
| Acceptance tests | Verify that the milestone's stated requirements are satisfied |
| Manual inspection | Identify issues that automated tests cannot reliably detect |

Not every change requires every test category. The developer must identify which categories apply and justify any exclusions in the implementation notes.

### 4.3 Project-specific integration testing

For Kernos Chess, integration testing must cover the relevant parts of the application.

Depending on the milestone, this includes:

**Backend**
- API behaviour.
- Request validation.
- Error handling.
- Engine process management.
- PGN import and analysis jobs.
- Database operations where applicable.
- Concurrent request handling.

**Chess engine and neural model**
- Legal move generation.
- Position evaluation.
- Search output.
- Model loading and inference.
- A short demonstration using the actual implemented KCI model.
- Runtime performance and resource consumption.

A demonstration must not substitute for automated correctness tests.

If the milestone does not yet contain a trained KCI model, the developer must not present a placeholder or external engine as a demonstration of the KCI model. The missing capability must be recorded accurately.

**Frontend**
- Page rendering.
- Navigation.
- Layout coherence.
- Interactive controls.
- Error and loading states.
- Backend integration.
- Responsive behaviour where required.

**Integrated application**
- A representative user workflow must be exercised whenever the relevant components are available.
- Backend and frontend behaviour must be checked together.
- The application must be inspected for obvious functional and visual defects.

### 4.4 Regression testing

Existing functionality must be tested after changes that could affect it.

A new feature passing its own tests does not establish that the rest of the application remains functional.

Developers must maintain and expand regression tests as the project develops.

### 4.5 Failed tests

A failed test must be investigated.

Developers must not simply remove, weaken or bypass a failing test to obtain a successful build.

If a test is genuinely invalid or obsolete, its replacement or removal must be justified and documented.

Known failures must be recorded in the milestone documentation.

A milestone cannot be marked complete while an unresolved failure violates its acceptance criteria.

---

## 5. Evidence requirements

### 5.1 Evidence directory

Every implementation pass must generate evidence in a dedicated versioned directory:

```text
evidence/
└── <version>/
    ├── build/
    ├── tests/
    ├── runtime/
    ├── recordings/
    ├── screenshots/
    ├── benchmarks/
    └── logs/
```

The directory structure may be adapted to the milestone, but evidence must remain organised and attributable to the relevant version.

Evidence from different milestones must not be mixed without clear identification.

### 5.2 Required evidence

Evidence must be appropriate to the work performed.

It may include:

| Evidence | Examples |
|---|---|
| Build evidence | Compiler output, build logs, generated artefact information |
| Test evidence | Test reports, test logs, pass/fail summaries |
| Runtime evidence | Application logs, server logs, engine output |
| Recordings | MP4 demonstrations of application or engine functionality |
| Screenshots | Frontend pages, chessboards, analysis results, error states |
| Benchmarks | CSV data, graphs, latency measurements, throughput measurements |
| Diagnostics | Crash reports, profiling output, memory measurements |
| Integration evidence | Browser logs, API responses and end-to-end workflow results |

Not every category must contain files in every milestone. The developer must record which evidence categories were relevant and why any were omitted.

### 5.3 Demonstration recordings

Where a visual or interactive feature is implemented, an appropriate demonstration should be recorded.

For Kernos Chess, recordings may include:

- Loading the application.
- Starting a game.
- Making moves against KCI.
- Importing a PGN.
- Reviewing an imported game.
- Viewing analysis results.
- Interacting with relevant frontend controls.

Recordings should demonstrate actual runtime behaviour, not simulated or fabricated output.

MP4 is the preferred recording format.

### 5.4 Benchmark evidence

Performance claims must be supported by measured data.

Where relevant, record:

- Test environment.
- Hardware.
- Software and model versions.
- Test configuration.
- Number of iterations.
- Measurement units.
- Raw results.
- Summary statistics.

Graphs should be generated from recorded measurements rather than manually constructed to illustrate expected performance.

### 5.5 Evidence inspection

Generating evidence is not sufficient.

Developers must carefully inspect the evidence and identify:

- Functional defects.
- Visual defects.
- Incorrect outputs.
- Inconsistent behaviour.
- Unexpected resource consumption.
- Performance regressions.
- Missing requirements.
- Incorrect assumptions.
- Discrepancies between expected and observed behaviour.

When evidence reveals a defect, the developer must correct it and repeat the relevant tests.

The resulting evidence must correspond to the final implementation, not an earlier version that was subsequently changed.

### 5.6 Evidence integrity

Evidence must be genuine and reproducible.

Developers must not:

- Fabricate screenshots or logs.
- Edit test results to conceal failures.
- Present mocked functionality as a real implementation.
- Omit relevant failures from the summary.
- Present benchmark results without their testing conditions.

Evidence should include enough information to identify which build, commit or implementation version produced it.

---

## 6. Build requirements

Every completed milestone must produce a working build.

### 6.1 Build verification

The developer must:

1. Execute the appropriate build process.
2. Check the build output.
3. Verify that the expected artefacts exist.
4. Run the resulting application or component.
5. Perform relevant smoke tests.
6. Record build evidence.

A successful compiler exit code alone is insufficient.

### 6.2 Reproducibility

Build instructions must be documented sufficiently for another developer to reproduce the build.

Where applicable, record:

- Required toolchain.
- Compiler and runtime versions.
- Dependency versions.
- Build configuration.
- Required environment variables.
- Build commands.
- Output locations.

### 6.3 Broken builds

A milestone must not be marked complete if its required build is broken.

If the build cannot be completed, the milestone must be marked **INTERRUPTED**.

The cause must be documented, including any known partial implementation and outstanding work.

---

## 7. Documentation requirements

Documentation is a mandatory part of every completed implementation pass.

### 7.1 Change documentation

Every implementation pass must produce a new change summary under:

```text
docs/
└── changes/
    ├── <version>-<milestone>.md
    └── ...
```

Each completed milestone must have its own change document.

Existing change documents must not be silently overwritten.

### 7.2 Required change summary contents

Every change document must include:

1. **Milestone identification**
   - Version.
   - Milestone identifier.
   - Date.
   - Completion status.

2. **Objective**
   - What the milestone intended to achieve.

3. **Implementation summary**
   - What was implemented.
   - Which files and components changed.
   - Important implementation decisions.

4. **Architecture**
   - Relevant architectural changes.
   - New interfaces.
   - Dependencies.
   - Data flow and component interactions where relevant.

5. **Testing**
   - Tests executed.
   - Test results.
   - Failed tests and their resolution.
   - Tests not executed and the reason.

6. **Evidence**
   - Location of the corresponding `evidence/<version>/` directory.
   - References to relevant recordings, screenshots, logs and benchmark data.

7. **Implementation notes**
   - Important technical details.
   - Limitations.
   - Known issues.
   - Decisions made during implementation.

8. **Further considerations**
   - Potential improvements.
   - Technical risks.
   - Dependencies on future milestones.
   - Work deliberately deferred.

9. **Build status**
   - Build command.
   - Build result.
   - Verified output artefacts.

### 7.3 Architecture documentation

Architecture documentation belongs under `docs/`, separate from the main README.

Examples include:

```text
docs/
├── architecture/
│   ├── engine.md
│   ├── backend.md
│   ├── frontend.md
│   └── training.md
└── changes/
    ├── 0.0.1-A.md
    └── 0.0.1-B.md
```

Architecture documentation should explain system structure, component responsibilities, interfaces, dependencies and design decisions.

The main README is not required to explain the entire architecture.

### 7.4 README requirements

The README should explain the project itself.

It should provide relevant information such as:

- Project purpose.
- Main capabilities.
- Current development status.
- Installation and build instructions.
- Basic usage.
- Links to relevant documentation.

It should not become an unnecessarily large substitute for dedicated architecture documentation.

---

## 8. Milestone completion requirements

A milestone is complete only when all applicable requirements have been satisfied.

### 8.1 Completion checklist

- [ ] Scope and acceptance criteria were established.
- [ ] Implementation was completed.
- [ ] Relevant automated tests passed.
- [ ] Relevant integration and regression tests passed.
- [ ] Manual inspection was performed where required.
- [ ] Evidence was generated.
- [ ] Evidence was carefully inspected.
- [ ] Identified defects were corrected.
- [ ] Final tests were rerun after corrections.
- [ ] A working build was produced.
- [ ] Runtime or smoke testing was completed.
- [ ] Evidence was saved under `evidence/<version>/`.
- [ ] A new change summary was written under `docs/changes/`.
- [ ] Known limitations and further considerations were documented.

A checklist item may be marked not applicable only when its exclusion is justified in the change summary.

### 8.2 Completion status

Every implementation pass must end with one of the following statuses:

**COMPLETE**

All required work, testing, evidence, documentation and build verification have been completed. The milestone satisfies its acceptance criteria.

**INTERRUPTED**

The task ended without satisfying all completion requirements.

This includes situations where:

- Implementation remains incomplete.
- Required tests have not been completed.
- Evidence has not been generated or inspected.
- Documentation has not been written.
- The build is broken.
- A required acceptance criterion remains unsatisfied.

An interrupted milestone must document:

- Work completed.
- Work remaining.
- Current build status.
- Tests completed and outstanding.
- Known defects.
- Reason for interruption.
- Recommended next steps.

Partial progress must never be represented as a completed milestone.

### 8.3 Explicit exceptions

These requirements are mandatory unless an exception is explicitly authorised.

An exception must:

1. Identify the requirement being waived.
2. Explain why the exception is necessary.
3. Define its scope.
4. State its expected consequences.
5. Identify any compensating measures.
6. Be recorded in the relevant milestone documentation.

An undocumented assumption that a requirement does not apply is not an authorised exception.

---

## 9. Development workflow

Every implementation pass must follow this general sequence:

```text
DESIGN
  |
  v
DEFINE MILESTONE
  |
  v
IMPLEMENT SMALL CHANGE
  |
  v
BUILD
  |
  v
RUN TESTS
  |
  v
INSPECT RESULTS
  |
  v
FIX DEFECTS
  |
  v
REPEAT TESTING
  |
  v
GENERATE EVIDENCE
  |
  v
INSPECT EVIDENCE
  |
  v
FINAL BUILD AND VERIFICATION
  |
  v
WRITE CHANGE DOCUMENTATION
  |
  v
ASSESS COMPLETION
  |
  +---- All requirements satisfied? ----+
  |                                     |
 YES                                    NO
  |                                     |
  v                                     v
COMPLETE                           INTERRUPTED
```

This workflow is mandatory. The exact order of individual tests may vary, but evidence inspection, final verification and documentation must not be omitted.

---

## 10. Engineering philosophy

The project must favour verified progress over rapid but uncertain implementation.

A small, working milestone is preferable to a large collection of partially implemented features.

A successful build is necessary, but not sufficient. Functionality must be tested, results must be inspected, evidence must be retained and changes must be documented.

Developers must be able to explain what they implemented, why they implemented it, how it works and how they verified it.

The objective is to make every implementation pass:

- Small enough to understand.
- Specific enough to verify.
- Tested enough to trust.
- Documented enough to reproduce.
- Complete enough to serve as a reliable foundation for the next milestone.

**No milestone is considered finished merely because the code has been written. It is finished when the implementation works, the evidence supports that conclusion, the build is verified and the documentation is complete.**
