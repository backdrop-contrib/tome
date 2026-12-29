# Tome

Tome is an experimental Backdrop module for generating static websites and digital publications from Backdrop content.

It is inspired by the [Drupal project tome](https://www.drupal.org/project/tome).

## Current scope

The module provides an administration form at **Configuration > Content authoring > Tome (admin/config/content/tome)**.

CSS and JavaScript aggregation must be disabled before generating a static site. Tome relies on individual CSS and JavaScript references in rendered pages to discover and copy their files; aggregated files are not currently supported. At **Configuration > Development > Performance (/admin/config/development/performance)**, disable **Aggregate and compress CSS files** and **Aggregate JavaScript files**. Tome checks these settings and prevents generation if either is enabled.

The module requests published pages over HTTP, allowing Backdrop to render each page for an anonymous visitor using the active theme. Successful HTML responses are written to the configured output directory.

The module requests the configured front page, published node pages, and taxonomy term pages associated with those published nodes. The generator discovers asset references in HTML elements and inline CSS, follows local CSS @import dependencies recursively, and records CSS url() resources such as images and fonts. URLs are resolved against the containing page or stylesheet and deduplicated. Local assets are copied beneath an `assets/` directory in the output, preserving their URL path structure. Query strings are represented in destination filenames with a short hash to avoid collisions. HTML asset references and CSS imports/resource URLs are rewritten to relative paths to the copied files. External assets are left at their original URLs and are not fetched.

Backdrop pager links are discovered in rendered pages. Additional pages are requested using their original query-string URLs (for example, `home?page=1`) and written to static paths such as `home/page/2/`. The first page retains its normal output path; subsequent pages are stored in a page/ subdirectory beneath the page's URL alias. Pager links are rewritten to these static paths. Page discovery follows pager links recursively, with a limit of 500 additional pager pages.

For the front page, the root index.html contains the first page, while the home directory stores additional pages of a front-page View:
```text
index.html              ← front page, page 1
home/page/2/index.html  ← front page, page 2
home/page/3/index.html  ← front page, page 3
```
For other paginated pages, the page's own alias serves as the directory:
```text
news/index.html
news/page/2/index.html
news/page/3/index.html
```

After generation, the administration form displays a report listing generated pages, skipped pages (HTTP 401, 403, or 404), failures, and discovered asset references. A 404 is reported as not found or hidden from anonymous visitors because the response alone cannot distinguish a genuinely missing page from a URL not accessible to anonymous visitors, for example, content types such as cards.

The output directory is `../tome-output`, relative to the Backdrop installation directory. Output directories must resolve outside the web document root and be writable by the web server.

## SSL certificate validation

Tome retrieves generated pages through `backdrop_http_request()`. When the Backdrop site uses HTTPS, PHP must be able to validate the site's SSL certificate. Publicly trusted certificates normally work without additional configuration.

Local development environments and other installations may use self-signed certificates or certificates issued by a private certificate authority. In those cases, PHP must be configured to trust the certificate or issuing CA, typically through its configured CA bundle (for example, `openssl.cafile`). If certificate validation fails, Tome may be unable to retrieve pages. Do not disable certificate verification as a workaround.

## Important limitations

This is an initial development prototype, not yet a complete static-site publisher:

- It discovers the front page, published nodes, and taxonomy term pages indexed for those published nodes. Taxonomy term pages are requested through their normal Backdrop routes and rendered with the active theme.
- Public accessibility is determined by the anonymous HTTP response.
- It discovers stylesheet, script, image, media, icon, and preload references in HTML, plus inline CSS imports and resources referenced by local stylesheets. External stylesheets are listed but not fetched for recursive discovery.
- It copies local CSS, JavaScript, images, fonts, media, and other discovered assets, and rewrites HTML/CSS references to successfully copied assets.
- It rewrites discovered pager links to generated static paths, but does not yet generally rewrite other internal page links. Those links may still refer to the source Backdrop site or use root-relative paths.
- External assets remain external and may prevent the generated site from being fully self-contained.
- Asset retrieval, parsing, or writing problems are listed as asset warnings in the generation report.
- It does not yet discover non-node routes other than indexed taxonomy term pages and pages linked through recognized pager controls. Other arbitrary site paths are not discovered.
- The administration form uses Backdrop's Batch API to spread page and asset processing across multiple requests. Individual HTTP requests still run to completion within a batch step, so an unusually slow response can delay progress.
- Pages returning HTTP 401, 403, or 404 are skipped. Other unsuccessful responses and filesystem errors are reported as failures.

Review the generated output before using it as a public website.

## Installation

**Typically used on local or development servers, or on a restricted editorial site that publishes to a separate public static website.**

- Install this module using the official Backdrop CMS instructions at
  https://docs.backdropcms.org/documentation/extend-with-modules.

- Visit the permissions page under Administration > Configuration >
User accounts > Permissions (admin/config/people/permissions) and select roles that can administer Tome.

- To generate a static website, go to **Configuration > Content authoring > Tome (admin/config/content/tome)**.

## Documentation
Additional documentation is located in the Wiki:
https://github.com/backdrop-contrib/tome/wiki/Documentation.


## Issues
Bugs and Feature Requests should be reported in the Issue Queue:
https://github.com/backdrop-contrib/tome/issues.


## Current Maintainers
- [izmeez](https://github.com/izmeez)
- Seeking additional maintainers


## Credits
- Created for Backdrop CMS by [izmeez](https://github.com/izmeez/).
- Development assisted by AI (LLM).
- Testing during development facilitated by the [Sample animal content](https://github.com/backdrop-contrib/sample_animal_content) module.


## License
This project is GPL v2 software.
See the LICENSE.txt file in this directory for complete text.
