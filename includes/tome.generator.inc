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
 * Generates a static copy of the front page and published nodes.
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
    $nodes = node_load_multiple(array_keys($result['node']));
    foreach ($nodes as $node) {
      $node_url = url('node/' . $node->nid, array('absolute' => TRUE));
      $pages[$node_url] = array(
        'path' => parse_url($node_url, PHP_URL_PATH),
        'label' => $node->title,
      );
    }
  }

  $written = 0;
  $generated = array();
  $skipped = array();
  $failures = array();
  $assets = array();
  $asset_errors = array();
  $base_path = base_path();

  foreach ($pages as $url => $page) {
    $response = backdrop_http_request($url, array('timeout' => 30, 'max_redirects' => 3));
    if (empty($response->code) || $response->code != 200 || !isset($response->data)) {
      $status_code = !empty($response->code) ? (int) $response->code : 0;
      $status_message = !empty($response->status_message) ? $response->status_message : '';

      // Backdrop may return 404 for paths hidden from anonymous visitors.
      // A 404 alone cannot distinguish a hidden path from a missing page.
      if (in_array($status_code, array(401, 403, 404))) {
        $reason = 'HTTP ' . $status_code;
        if ($status_message !== '') {
          $reason .= ': ' . $status_message;
        }
        if ($status_code == 404) {
          $reason .= ' (not found or hidden from anonymous visitors)';
        }
        $skipped[] = array(
          'path' => $page['path'],
          'reason' => $reason,
        );
      }
      else {
        $reason = !empty($response->error) ? $response->error : $status_message;
        if ($reason === '') {
          $reason = $status_code ? 'Unexpected HTTP status ' . $status_code : 'HTTP request failed';
        }
        elseif ($status_code) {
          $reason = 'HTTP ' . $status_code . ': ' . $reason;
        }
        $failures[] = array(
          'path' => $page['path'],
          'reason' => $reason,
        );
      }
      continue;
    }

    // Discover referenced assets before writing the page. This pass records
    // references only; copying assets and rewriting URLs are separate steps.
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

    $relative_path = tome_path_from_url_path($page['path'], $base_path);
    if ($relative_path === FALSE) {
      $failures[] = array('path' => $page['path'], 'reason' => 'URL path could not be mapped safely.');
      continue;
    }

    $target = $directory . DIRECTORY_SEPARATOR . str_replace('/', DIRECTORY_SEPARATOR, $relative_path);
    $target_directory = dirname($target);
    if (!is_dir($target_directory) && !@mkdir($target_directory, 0755, TRUE) && !is_dir($target_directory)) {
      $failures[] = array('path' => $page['path'], 'reason' => 'Could not create the destination directory.');
      continue;
    }

    if (@file_put_contents($target, $response->data) === FALSE) {
      $failures[] = array('path' => $page['path'], 'reason' => 'Could not write the HTML file.');
      continue;
    }
    $written++;
    $generated[] = array(
      'path' => $page['path'],
      'label' => $page['label'],
    );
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
    'message' => '',
  );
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
