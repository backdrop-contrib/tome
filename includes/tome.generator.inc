<?php
/**
 * @file
 * Static site generation functions for Tome.
 */

module_load_include('inc', 'tome', 'includes/tome.assets');

/**
 * Resolves and prepares the output directory.
 *
 * Relative paths are resolved from BACKDROP_ROOT. The resulting directory
 * must be outside the web document root.
 *
 * @param string $path
 *   The configured relative or absolute directory path.
 *
 * @return string|false
 *   The canonical writable directory path, or FALSE on failure.
 */
function tome_prepare_output_directory($path) {
  $path = trim($path);
  if ($path === '' || strpos($path, "\0") !== FALSE) {
    return FALSE;
  }

  // Accept Unix absolute paths, Windows drive paths, and UNC paths.
  if (preg_match('@^(?:[A-Za-z]:[\\/]|[\\\\]{2}|/)@', $path)) {
    $directory = $path;
  }
  else {
    $directory = BACKDROP_ROOT . DIRECTORY_SEPARATOR . $path;
  }

  if (!is_dir($directory) && !@mkdir($directory, 0755, TRUE) && !is_dir($directory)) {
    return FALSE;
  }

  $real_directory = realpath($directory);
  $document_root = !empty($_SERVER['DOCUMENT_ROOT']) ? $_SERVER['DOCUMENT_ROOT'] : BACKDROP_ROOT;
  $real_root = realpath($document_root);
  if ($real_directory === FALSE || $real_root === FALSE || !is_writable($real_directory)) {
    return FALSE;
  }

  $root_prefix = rtrim($real_root, DIRECTORY_SEPARATOR) . DIRECTORY_SEPARATOR;
  $compare_directory = $real_directory;
  $compare_root = $real_root;
  if (DIRECTORY_SEPARATOR === '\\') {
    $compare_directory = strtolower($compare_directory);
    $compare_root = strtolower($compare_root);
    $root_prefix = strtolower($root_prefix);
  }

  if ($compare_directory === $compare_root || strpos($compare_directory . DIRECTORY_SEPARATOR, $root_prefix) === 0) {
    return FALSE;
  }

  return $real_directory;
}

/**
 * Generates a static copy of the front page, published nodes, and taxonomy terms.
 *
 * Pages are requested over HTTP so Backdrop renders them as an anonymous
 * visitor would see them, including the active theme and access checks.
 *
 * @param string $output_directory
 *   The relative or absolute output directory.
 *
 * @return array
 *   A result array containing success, directory, generated, skipped,
 *   failures and message keys.
 */
function tome_generate_site($output_directory) {
  module_load_include('inc', 'tome', 'includes/tome.generator');
  module_load_include('inc', 'tome', 'includes/tome.assets');

  $preprocess_css = config_get('system.core', 'preprocess_css');
  $preprocess_js = config_get('system.core', 'preprocess_js');
  if ($preprocess_css || $preprocess_js) {
    return array(
      'success' => FALSE,
      'directory' => '',
      'written' => 0,
      'generated' => array(),
      'skipped' => array(),
      'failures' => array(),
      'assets' => array(),
      'asset_errors' => array(),
      'copied_assets' => 0,
      'message' => t('Disable CSS and JavaScript aggregation in Performance settings before generating the site.'),
    );
  }

  $directory = tome_prepare_output_directory($output_directory);
  if ($directory === FALSE) {
    return array(
      'success' => FALSE,
      'directory' => '',
      'written' => 0,
      'generated' => array(),
      'skipped' => array(),
      'failures' => array(),
      'assets' => array(),
      'asset_errors' => array(),
      'copied_assets' => 0,
      'message' => t('The output directory is invalid or is not writable.'),
    );
  }

  $pages = array();

  // Include the configured front page, which may be a node, View, or other
  // Backdrop route.
  $front_url = url('<front>', array('absolute' => TRUE));
  $pages[$front_url] = array('path' => parse_url($front_url, PHP_URL_PATH), 'label' => t('Front page'));

  // Discover published nodes. The anonymous HTTP request below is the final
  // authority on whether each page is publicly accessible.
  $query = new EntityFieldQuery();
  $query->entityCondition('entity_type', 'node')
    ->propertyCondition('status', 1)
    ->propertyOrderBy('nid', 'ASC');
  $result = $query->execute();
  if (!empty($result['node'])) {
    $node_ids = array_keys($result['node']);
    $nodes = node_load_multiple($node_ids);
    foreach ($nodes as $node) {
      $node_url = url('node/' . $node->nid, array('absolute' => TRUE));
      $pages[$node_url] = array(
        'path' => parse_url($node_url, PHP_URL_PATH),
        'label' => $node->title,
      );
    }

    // Discover taxonomy terms indexed for the published nodes. The term pages
    // themselves are requested over HTTP below, so anonymous access rules and
    // the active theme determine the final output.
    if (module_exists('taxonomy')) {
      $term_ids = db_select('taxonomy_index', 'ti')
        ->fields('ti', array('tid'))
        ->condition('nid', $node_ids, 'IN')
        ->distinct()
        ->orderBy('tid')
        ->execute()
        ->fetchCol();

      foreach ($term_ids as $term_id) {
        $term = taxonomy_term_load($term_id);
        if (!$term) {
          continue;
        }
        $term_url = url('taxonomy/term/' . $term_id, array('absolute' => TRUE));
        $pages[$term_url] = array(
          'path' => parse_url($term_url, PHP_URL_PATH),
          'label' => t('Taxonomy term: @name', array('@name' => $term->name)),
        );
      }
    }
  }

  $written = 0;
  $generated = array();
  $skipped = array();
  $failures = array();
  $assets = array();
  $asset_errors = array();
  $page_outputs = array();
  $base_path = base_path();
  $page_queue = array_keys($pages);
  $processed_pages = array();
  $pager_pages_discovered = 0;
  $page_aliases = array();
  $pager_page_limit = 500;
  $pager_limit_reached = FALSE;

  // Process a queue because rendering a page can reveal additional View pager
  // pages. The URL-keyed page collection prevents duplicate requests. The
  // discovery limit applies only to pager pages, not ordinary site content.
  while (!empty($page_queue)) {
    $url = array_shift($page_queue);
    if (isset($processed_pages[$url])) {
      continue;
    }
    $processed_pages[$url] = TRUE;
    $page = $pages[$url];
    $response = backdrop_http_request($url, array('timeout' => 30, 'max_redirects' => 3));
    if (empty($response->code) || $response->code != 200 || !isset($response->data)) {
      $status_code = !empty($response->code) ? (int) $response->code : 0;
      $status_message = !empty($response->status_message) ? $response->status_message : '';
      if (in_array($status_code, array(401, 403, 404))) {
        $reason = 'HTTP ' . $status_code;
        if ($status_message !== '') {
          $reason .= ': ' . $status_message;
        }
        if ($status_code == 404) {
          $reason .= ' (not found or hidden from anonymous visitors)';
        }
        $skipped[] = array('path' => $page['path'], 'reason' => $reason);
      }
      else {
        $reason = !empty($response->error) ? $response->error : $status_message;
        if ($reason === '') {
          $reason = $status_code ? 'Unexpected HTTP status ' . $status_code : 'HTTP request failed';
        }
        elseif ($status_code) {
          $reason = 'HTTP ' . $status_code . ': ' . $reason;
        }
        $failures[] = array('path' => $page['path'], 'reason' => $reason);
      }
      continue;
    }

    // Discover additional View pages from links inside Backdrop pager markup.
    // Requests retain the original query string; output paths are mapped later.
    foreach (tome_discover_pager_urls($response->data, $url) as $pager_url) {
      // A pager may use an alias for the first page (for example, /home)
      // even when the configured front-page URL is /. Remember that alias so
      // first/previous links can be mapped to the already generated page.
      if (tome_pager_page_number($url) === 0 && tome_pager_page_number($pager_url) > 0) {
        $page_alias = tome_pager_base_url($pager_url);
        if ($page_alias !== FALSE && $page_alias !== $url) {
          $page_aliases[$page_alias] = $url;
        }
      }
      if (!isset($pages[$pager_url])) {
        if ($pager_pages_discovered >= $pager_page_limit) {
          $pager_limit_reached = TRUE;
          continue;
        }
        $pager_label = t('View page @page', array(
          '@page' => tome_pager_page_number($pager_url) + 1,
        ));
        $pages[$pager_url] = array(
          'path' => tome_page_report_path($pager_url),
          'label' => $pager_label,
        );
        $page_queue[] = $pager_url;
        $pager_pages_discovered++;
      }
    }

    $asset_result = tome_discover_html_assets($response->data, $url);
    foreach ($asset_result['assets'] as $asset) {
      $assets[$asset['url']] = $asset;
    }
    if ($asset_result['error'] !== '') {
      $asset_errors[] = array('path' => $page['path'], 'reason' => $asset_result['error']);
    }

    $css_result = tome_discover_css_assets($asset_result['assets'], $url);
    foreach ($css_result['assets'] as $asset) {
      $assets[$asset['url']] = $asset;
    }
    foreach ($css_result['errors'] as $error) {
      $asset_errors[] = array(
        'path' => $page['path'],
        'reason' => ($error['url'] !== '' ? $error['url'] . ': ' : '') . $error['reason'],
      );
    }

    $relative_path = tome_output_path_from_page_url($url, $base_path);
    if ($relative_path === FALSE) {
      $failures[] = array('path' => $page['path'], 'reason' => 'URL path could not be mapped safely.');
      continue;
    }
    $page_outputs[] = array(
      'url' => $url,
      'path' => $page['path'],
      'relative_path' => $relative_path,
      'html' => $response->data,
      'label' => $page['label'],
    );
  }

  if ($pager_limit_reached) {
    $failures[] = array(
      'path' => '',
      'reason' => t('The pager discovery limit of @limit additional pages was reached; some pager pages may not have been generated.', array(
        '@limit' => $pager_page_limit,
      )),
    );
  }

  // Retrieve local assets before rewriting any CSS so every stylesheet can
  // refer to the complete set of successfully retrieved dependencies.
  $asset_contents = array();
  $asset_map = array();
  foreach ($assets as $asset_url => $asset) {
    if (empty($asset['local'])) {
      continue;
    }
    $asset_path = tome_asset_output_path($asset_url);
    if ($asset_path === FALSE) {
      $asset_errors[] = array('path' => $asset_url, 'reason' => 'Asset URL could not be mapped safely.');
      continue;
    }
    $response = backdrop_http_request($asset_url, array('timeout' => 30, 'max_redirects' => 3));
    if (empty($response->code) || $response->code != 200 || !isset($response->data)) {
      $reason = !empty($response->error) ? $response->error :
        (!empty($response->status_message) ? $response->status_message : 'Asset request failed');
      $asset_errors[] = array('path' => $asset_url, 'reason' => $reason);
      continue;
    }
    $asset_contents[$asset_url] = $response->data;
    $asset_map[$asset_url] = $asset_path;
  }

  $copied_assets = 0;
  // Write non-CSS resources first. Stylesheets can then be rewritten against
  // the actual set of resources that were successfully copied.
  foreach ($asset_map as $asset_url => $asset_path) {
    if ($assets[$asset_url]['type'] === 'stylesheet') {
      continue;
    }
    $target = $directory . DIRECTORY_SEPARATOR . str_replace('/', DIRECTORY_SEPARATOR, $asset_path);
    $target_directory = dirname($target);
    if (!is_dir($target_directory) && !@mkdir($target_directory, 0755, TRUE) && !is_dir($target_directory)) {
      $asset_errors[] = array('path' => $asset_url, 'reason' => 'Could not create the asset destination directory.');
      unset($asset_map[$asset_url], $asset_contents[$asset_url]);
      continue;
    }
    if (@file_put_contents($target, $asset_contents[$asset_url]) === FALSE) {
      $asset_errors[] = array('path' => $asset_url, 'reason' => 'Could not write the copied asset.');
      unset($asset_map[$asset_url], $asset_contents[$asset_url]);
      continue;
    }
    $assets[$asset_url]['copied_to'] = $asset_path;
    $copied_assets++;
  }

  foreach ($asset_map as $asset_url => $asset_path) {
    if ($assets[$asset_url]['type'] !== 'stylesheet') {
      continue;
    }
    $css = tome_rewrite_css_asset($asset_contents[$asset_url], $asset_url, $asset_path, $asset_map);
    $target = $directory . DIRECTORY_SEPARATOR . str_replace('/', DIRECTORY_SEPARATOR, $asset_path);
    $target_directory = dirname($target);
    if (!is_dir($target_directory) && !@mkdir($target_directory, 0755, TRUE) && !is_dir($target_directory)) {
      $asset_errors[] = array('path' => $asset_url, 'reason' => 'Could not create the stylesheet destination directory.');
      unset($asset_map[$asset_url]);
      continue;
    }
    if (@file_put_contents($target, $css) === FALSE) {
      $asset_errors[] = array('path' => $asset_url, 'reason' => 'Could not write the copied stylesheet.');
      unset($asset_map[$asset_url]);
      continue;
    }
    $assets[$asset_url]['copied_to'] = $asset_path;
    $copied_assets++;
  }

  $page_output_map = array();
  foreach ($page_outputs as $page_output) {
    $page_output_map[$page_output['url']] = $page_output['relative_path'];
  }
  foreach ($page_aliases as $alias_url => $original_url) {
    if (isset($page_output_map[$original_url])) {
      $page_output_map[$alias_url] = $page_output_map[$original_url];
    }
  }

  foreach ($page_outputs as $page_output) {
    $html = tome_rewrite_html_assets(
      $page_output['html'],
      $page_output['url'],
      $page_output['relative_path'],
      $asset_map
    );
    $html = tome_rewrite_html_pager_links(
      $html,
      $page_output['url'],
      $page_output['relative_path'],
      $page_output_map
    );
    $html = tome_remove_login_links($html, $page_output['url']);
    $target = $directory . DIRECTORY_SEPARATOR . str_replace('/', DIRECTORY_SEPARATOR, $page_output['relative_path']);
    $target_directory = dirname($target);
    if (!is_dir($target_directory) && !@mkdir($target_directory, 0755, TRUE) && !is_dir($target_directory)) {
      $failures[] = array('path' => $page_output['path'], 'reason' => 'Could not create the destination directory.');
      continue;
    }
    if (@file_put_contents($target, $html) === FALSE) {
      $failures[] = array('path' => $page_output['path'], 'reason' => 'Could not write the HTML file.');
      continue;
    }
    $written++;
    $generated[] = array('path' => $page_output['path'], 'label' => $page_output['label']);
  }

  return array(
    'success' => TRUE,
    'directory' => $directory,
    'written' => $written,
    'generated' => $generated,
    'skipped' => $skipped,
    'failures' => $failures,
    'assets' => array_values($assets),
    'asset_errors' => $asset_errors,
    'copied_assets' => $copied_assets,
    'message' => '',
  );
}

/**
 * Finds additional page URLs linked by Backdrop pager controls.
 *
 * Only numeric page parameters on same-origin links inside pager markup are
 * considered. This avoids treating unrelated query strings as pagination.
 *
 * @param string $html
 *   The rendered HTML response.
 * @param string $page_url
 *   The absolute URL of the rendered page.
 *
 * @return array
 *   Unique absolute URLs for additional pager pages.
 */
function tome_discover_pager_urls($html, $page_url) {
  if (!class_exists('DOMDocument')) {
    return array();
  }

  $document = new DOMDocument();
  $previous = libxml_use_internal_errors(TRUE);
  $loaded = $document->loadHTML('<?xml encoding="UTF-8">' . $html, LIBXML_NONET);
  libxml_clear_errors();
  libxml_use_internal_errors($previous);
  if (!$loaded) {
    return array();
  }

  $xpath = new DOMXPath($document);
  $resolution_url = $page_url;
  $base_nodes = $xpath->query('//base[@href]');
  if ($base_nodes->length) {
    $resolved_base = tome_resolve_asset_url($base_nodes->item(0)->getAttribute('href'), $page_url);
    if ($resolved_base !== FALSE) {
      $resolution_url = $resolved_base;
    }
  }

  $urls = array();
  $links = $xpath->query(
    '//*[contains(concat(" ", normalize-space(@class), " "), " pager ")]//a[@href]'
  );
  foreach ($links as $link) {
    $resolved = tome_resolve_asset_url($link->getAttribute('href'), $resolution_url);
    if ($resolved === FALSE || !tome_urls_same_origin($resolved, $page_url)) {
      continue;
    }

    $parts = parse_url($resolved);
    if (empty($parts['query'])) {
      continue;
    }
    parse_str($parts['query'], $query);
    if (!isset($query['page']) || !is_scalar($query['page']) ||
        !preg_match('/^[0-9]+$/', (string) $query['page'])) {
      continue;
    }

    // Backdrop's first page is page=0. It is the same output as the URL
    // without a page parameter, so canonicalize it to avoid a duplicate file.
    if ((int) $query['page'] === 0) {
      unset($query['page']);
      $resolved = $parts['scheme'] . '://' . $parts['host'] .
        (isset($parts['port']) ? ':' . $parts['port'] : '') .
        (isset($parts['path']) ? $parts['path'] : '/');
      if (!empty($query)) {
        $resolved .= '?' . http_build_query($query, '', '&');
      }
    }
    $urls[$resolved] = $resolved;
  }

  return array_values($urls);
}

/**
 * Determines whether two absolute HTTP URLs have the same origin.
 */
function tome_urls_same_origin($first, $second) {
  $a = parse_url($first);
  $b = parse_url($second);
  if ($a === FALSE || $b === FALSE || empty($a['host']) || empty($b['host'])) {
    return FALSE;
  }
  $a_port = isset($a['port']) ? $a['port'] : (strtolower($a['scheme']) === 'https' ? 443 : 80);
  $b_port = isset($b['port']) ? $b['port'] : (strtolower($b['scheme']) === 'https' ? 443 : 80);
  return strtolower($a['scheme']) === strtolower($b['scheme']) &&
    strtolower($a['host']) === strtolower($b['host']) && $a_port === $b_port;
}

/**
 * Returns the zero-based Backdrop pager index from a URL.
 */
function tome_pager_page_number($url) {
  $parts = parse_url($url);
  if (empty($parts['query'])) {
    return 0;
  }
  parse_str($parts['query'], $query);
  if (isset($query['page']) && is_scalar($query['page']) &&
      ctype_digit((string) $query['page'])) {
    return (int) $query['page'];
  }
  return 0;
}

/**
 * Returns a pager URL with its page parameter removed.
 *
 * @param string $url
 *   An absolute pager URL.
 *
 * @return string|false
 *   The absolute URL for the first page, or FALSE if the URL is invalid.
 */
function tome_pager_base_url($url) {
  $parts = parse_url($url);
  if ($parts === FALSE || empty($parts['scheme']) || empty($parts['host'])) {
    return FALSE;
  }
  $query = array();
  if (!empty($parts['query'])) {
    parse_str($parts['query'], $query);
  }
  unset($query['page']);

  $base_url = strtolower($parts['scheme']) . '://' . $parts['host'];
  if (isset($parts['port'])) {
    $base_url .= ':' . $parts['port'];
  }
  $base_url .= isset($parts['path']) ? $parts['path'] : '/';
  if (!empty($query)) {
    $base_url .= '?' . http_build_query($query, '', '&');
  }
  return $base_url;
}

/**
 * Returns a report-friendly path, retaining the original pager query string.
 */
function tome_page_report_path($url) {
  $parts = parse_url($url);
  $path = isset($parts['path']) ? $parts['path'] : '/';
  return $path . (!empty($parts['query']) ? '?' . $parts['query'] : '');
}

/**
 * Maps a Backdrop page URL to its static output filename.
 *
 * A pager index of zero maps to the ordinary page. Later pages are placed
 * beneath a page/N directory, where N is the human-readable page number.
 */
function tome_output_path_from_page_url($url, $base_path) {
  $parts = parse_url($url);
  if ($parts === FALSE || !isset($parts['path'])) {
    return FALSE;
  }
  $normal_path = tome_path_from_url_path($parts['path'], $base_path);
  if ($normal_path === FALSE || empty($parts['query'])) {
    return $normal_path;
  }

  parse_str($parts['query'], $query);
  if (!isset($query['page']) || !is_scalar($query['page']) ||
      !preg_match('/^[0-9]+$/', (string) $query['page'])) {
    return $normal_path;
  }
  $page_index = (int) $query['page'];
  if ($page_index === 0) {
    return $normal_path;
  }

  // The route portion is the path without its generated index.html suffix.
  $route = preg_replace('@(?:^|/)index\.html$@', '', $normal_path);
  $route = trim($route, '/');
  if ($route !== '' && strpos(basename($route), '.') !== FALSE) {
    return FALSE;
  }
  return ($route !== '' ? $route . '/' : '') . 'page/' . ($page_index + 1) . '/index.html';
}

/**
 * Rewrites Backdrop pager links to their generated static output paths.
 */
function tome_rewrite_html_pager_links($html, $page_url, $output_path, $page_output_map) {
  if (!class_exists('DOMDocument')) {
    return $html;
  }
  $document = new DOMDocument();
  $previous = libxml_use_internal_errors(TRUE);
  $loaded = $document->loadHTML('<?xml encoding="UTF-8">' . $html, LIBXML_NONET);
  libxml_clear_errors();
  libxml_use_internal_errors($previous);
  if (!$loaded) {
    return $html;
  }

  $xpath = new DOMXPath($document);
  $resolution_url = $page_url;
  $base_nodes = $xpath->query('//base[@href]');
  if ($base_nodes->length) {
    $resolved_base = tome_resolve_asset_url($base_nodes->item(0)->getAttribute('href'), $page_url);
    if ($resolved_base !== FALSE) {
      $resolution_url = $resolved_base;
    }
  }
  $links = $xpath->query(
    '//*[contains(concat(" ", normalize-space(@class), " "), " pager ")]//a[@href]'
  );
  foreach ($links as $link) {
    $resolved = tome_resolve_asset_url($link->getAttribute('href'), $resolution_url);
    if ($resolved === FALSE || !isset($page_output_map[$resolved])) {
      continue;
    }
    $link->setAttribute(
      'href',
      tome_relative_page_url($output_path, $page_output_map[$resolved])
    );
  }

  $output = $document->saveHTML();
  return preg_replace('/^<\?xml[^>]*>\s*/', '', $output);
}

/**
 * Removes login links that have no function in the generated static site.
 *
 * The comment-forbidden message is removed with its login link. Other login
 * links are removed individually, including their containing menu item when
 * that item contains no other links or submenu.
 *
 * @param string $html
 *   The generated page HTML.
 * @param string $page_url
 *   The source page URL, used to resolve relative login links.
 *
 * @return string
 *   The HTML with login links removed.
 */
function tome_remove_login_links($html, $page_url) {
  if (!class_exists('DOMDocument')) {
    return $html;
  }
  $document = new DOMDocument();
  $previous = libxml_use_internal_errors(TRUE);
  $loaded = $document->loadHTML('<?xml encoding="UTF-8">' . $html, LIBXML_NONET);
  libxml_clear_errors();
  libxml_use_internal_errors($previous);
  if (!$loaded) {
    return $html;
  }

  $xpath = new DOMXPath($document);
  $base_parts = parse_url($page_url);
  $links = $xpath->query('//a[@href]');
  // Collect the links first because removing nodes changes the live query.
  $login_links = array();
  foreach ($links as $link) {
    $resolved = tome_resolve_asset_url($link->getAttribute('href'), $page_url);
    if ($resolved === FALSE) {
      continue;
    }
    $resolved_parts = parse_url($resolved);
    if (strtolower($resolved_parts['scheme']) !== strtolower($base_parts['scheme']) ||
        strtolower($resolved_parts['host']) !== strtolower($base_parts['host']) ||
        (isset($resolved_parts['port']) ? $resolved_parts['port'] : NULL) !==
          (isset($base_parts['port']) ? $base_parts['port'] : NULL)) {
      continue;
    }
    $path = parse_url($resolved, PHP_URL_PATH);
    if ($path !== FALSE && preg_match('@(?:^|/)user/login/?$@', rawurldecode($path))) {
      $login_links[] = $link;
    }
  }

  foreach ($login_links as $link) {
    if (!$link->parentNode) {
      continue;
    }
    $comment_forbidden = $xpath->query(
      'ancestor-or-self::*[contains(concat(" ", normalize-space(@class), " "), " comment-forbidden ") or contains(concat(" ", normalize-space(@class), " "), " comment_forbidden ")][1]',
      $link
    );
    if ($comment_forbidden->length) {
      $remove = $comment_forbidden->item(0);
    }
    else {
      $menu_item = $xpath->query(
        'ancestor::li[.//a][1]',
        $link
      );
      $remove = $link;
      if ($menu_item->length) {
        $item = $menu_item->item(0);
        if ($xpath->query('.//a', $item)->length === 1 && $xpath->query('.//ul', $item)->length === 0) {
          $remove = $item;
        }
      }
    }
    if ($remove->parentNode) {
      $remove->parentNode->removeChild($remove);
    }
  }

  $output = $document->saveHTML();
  return preg_replace('/^<\\?xml[^>]*>\\s*/', '', $output);
}

/**
 * Maps a local asset URL to a path beneath the output assets directory.
 *
 * @param string $asset_url
 *   An absolute asset URL.
 *
 * @return string|false
 *   A relative output path, or FALSE if the URL is unsafe.
 */
function tome_asset_output_path($asset_url) {
  $parts = parse_url($asset_url);
  if (empty($parts['path']) || strpos($parts['path'], "\\") !== FALSE) {
    return FALSE;
  }
  $path = rawurldecode($parts['path']);
  if (strpos($path, '\\') !== FALSE) {
    return FALSE;
  }
  $segments = explode('/', trim($path, '/'));
  foreach ($segments as $segment) {
    if ($segment === '' || $segment === '.' || $segment === '..' || strpos($segment, "\0") !== FALSE) {
      return FALSE;
    }
  }
  $relative = 'assets/' . implode('/', $segments);
  // Query strings can select different file variants. Keep those variants
  // separate while ignoring fragments, which are never sent to the server.
  if (!empty($parts['query'])) {
    $extension = pathinfo($relative, PATHINFO_EXTENSION);
    $suffix = '-' . substr(hash('sha256', $parts['query']), 0, 8);
    if ($extension !== '') {
      $relative = substr($relative, 0, -(strlen($extension) + 1)) . $suffix . '.' . $extension;
    }
    else {
      $relative .= $suffix;
    }
  }
  return $relative;
}

/**
 * Builds a relative URL from one generated file to another.
 *
 * @param string $from_file
 *   The generated file containing the reference.
 * @param string $to_file
 *   The generated destination file.
 *
 * @return string
 *   A relative URL using forward slashes.
 */
function tome_relative_output_url($from_file, $to_file) {
  $from = explode('/', dirname($from_file) === '.' ? '' : dirname($from_file));
  $to = explode('/', $to_file);
  while (!empty($from) && !empty($to) && $from[0] === $to[0]) {
    array_shift($from);
    array_shift($to);
  }
  $to = array_map('rawurlencode', $to);
  return str_repeat('../', count(array_filter($from, 'strlen'))) . implode('/', $to);
}

/**
 * Builds a relative page URL without exposing the index.html filename.
 *
 * Static pages are stored as directory index files, but links use the
 * corresponding directory URL, consistent with other generated page links.
 */
function tome_relative_page_url($from_file, $to_file) {
  $url = tome_relative_output_url($from_file, $to_file);
  if (substr($url, -10) === 'index.html') {
    $url = substr($url, 0, -10);
  }
  return $url;
}

/**
 * Rewrites URLs in a CSS file to their copied output locations.
 */
function tome_rewrite_css_asset($css, $source_url, $output_path, $asset_map) {
  $pattern = '/(@import\\s+(?:url\\(\\s*)?)(["\\x27]?)([^"\\x27)\\s;]+)(["\\x27]?)(\\s*\\)?)/i';
  $css = preg_replace_callback($pattern, function ($match) use ($source_url, $output_path, $asset_map) {
    $resolved = tome_resolve_asset_url($match[3], $source_url);
    if ($resolved === FALSE || !isset($asset_map[$resolved])) {
      return $match[0];
    }
    $replacement = tome_relative_output_url($output_path, $asset_map[$resolved]);
    return $match[1] . $match[2] . $replacement . $match[4] . $match[5];
  }, $css);

  $pattern = '/url\\(\\s*(["\\x27]?)([^"\\x27)]+)(["\\x27]?)\\s*\\)/i';
  return preg_replace_callback($pattern, function ($match) use ($source_url, $output_path, $asset_map) {
    $resolved = tome_resolve_asset_url(trim($match[2]), $source_url);
    if ($resolved === FALSE || !isset($asset_map[$resolved])) {
      return $match[0];
    }
    $replacement = tome_relative_output_url($output_path, $asset_map[$resolved]);
    return 'url(' . $match[1] . $replacement . $match[3] . ')';
  }, $css);
}

/**
 * Rewrites copied asset references in generated HTML.
 */
function tome_rewrite_html_assets($html, $page_url, $output_path, $asset_map) {
  if (!class_exists('DOMDocument')) {
    return $html;
  }
  $document = new DOMDocument();
  $previous = libxml_use_internal_errors(TRUE);
  $loaded = $document->loadHTML('<?xml encoding="UTF-8">' . $html, LIBXML_NONET);
  libxml_clear_errors();
  libxml_use_internal_errors($previous);
  if (!$loaded) {
    return $html;
  }
  $xpath = new DOMXPath($document);
  $resolution_url = $page_url;
  $base_nodes = $xpath->query('//base[@href]');
  if ($base_nodes->length) {
    $resolved_base = tome_resolve_asset_url($base_nodes->item(0)->getAttribute('href'), $page_url);
    if ($resolved_base !== FALSE) {
      $resolution_url = $resolved_base;
    }
  }
  $nodes = $xpath->query('//*[@src or @href or @poster or @data or @srcset or @style]');
  foreach ($nodes as $node) {
    foreach (array('src', 'href', 'poster', 'data') as $attribute) {
      if (!$node->hasAttribute($attribute)) {
        continue;
      }
      $resolved = tome_resolve_asset_url($node->getAttribute($attribute), $resolution_url);
      if ($resolved !== FALSE && isset($asset_map[$resolved])) {
        $node->setAttribute($attribute, tome_relative_output_url($output_path, $asset_map[$resolved]));
      }
    }
    if ($node->hasAttribute('srcset')) {
      $srcset = $node->getAttribute('srcset');
      foreach (tome_parse_srcset($srcset) as $reference) {
        $resolved = tome_resolve_asset_url($reference, $resolution_url);
        if ($resolved !== FALSE && isset($asset_map[$resolved])) {
          $srcset = str_replace($reference, tome_relative_output_url($output_path, $asset_map[$resolved]), $srcset);
        }
      }
      $node->setAttribute('srcset', $srcset);
    }
    if ($node->hasAttribute('style')) {
      $node->setAttribute('style', tome_rewrite_css_asset($node->getAttribute('style'), $resolution_url, $output_path, $asset_map));
    }
  }
  foreach ($xpath->query('//style') as $style_node) {
    $style_node->nodeValue = tome_rewrite_css_asset($style_node->textContent, $resolution_url, $output_path, $asset_map);
  }
  $output = $document->saveHTML();
  $output = preg_replace('/^<\\?xml[^>]*>\\s*/', '', $output);
  return $output;
}

/**
 * Maps a Backdrop URL path to a safe output filename.
 *
 * Paths without a filename extension are written as directory index files.
 *
 * @param string $url_path
 *   The path component of the requested URL.
 * @param string $base_path
 *   The Backdrop installation base path.
 *
 * @return string|false
 *   A relative filename using forward slashes, or FALSE if unsafe.
 */
function tome_path_from_url_path($url_path, $base_path) {
  $url_path = rawurldecode($url_path);
  $base_path = rawurldecode($base_path);

  if ($base_path !== '/' && strpos($url_path, $base_path) === 0) {
    $url_path = substr($url_path, strlen($base_path));
  }
  $url_path = trim($url_path, '/');

  if ($url_path === '') {
    return 'index.html';
  }

  $segments = explode('/', $url_path);
  foreach ($segments as $segment) {
    if ($segment === '' || $segment === '.' || $segment === '..' || strpos($segment, "\0") !== FALSE || strpos($segment, '\\') !== FALSE) {
      return FALSE;
    }
  }

  $last = end($segments);
  if (strpos($last, '.') !== FALSE) {
    return implode('/', $segments);
  }

  return implode('/', $segments) . '/index.html';
}
